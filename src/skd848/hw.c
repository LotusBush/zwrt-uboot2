/* SPDX-License-Identifier: GPL-2.0 */
#include "hw.h"
#include "flash.h"
#include "board.h"
#include <stdarg.h>

void *bw_memcpy(void *dst, const void *src, size_t n)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	while (n--)
		*d++ = *s++;
	return dst;
}

void *bw_memset(void *s, int c, size_t n)
{
	uint8_t *p = (uint8_t *)s;
	while (n--)
		*p++ = (uint8_t)c;
	return s;
}

const char *bw_strstr(const char *h, const char *n)
{
	uint32_t nl = bw_strlen(n);
	if (!nl) return h;
	while (*h) {
		if (bw_strncmp(h, n, nl) == 0) return h;
		h++;
	}
	return NULL;
}

int bw_memcmp(const void *a, const void *b, size_t n)
{
	const uint8_t *x = (const uint8_t *)a;
	const uint8_t *y = (const uint8_t *)b;
	while (n--) {
		if (*x != *y)
			return (int)*x - (int)*y;
		x++;
		y++;
	}
	return 0;
}

size_t bw_strlen(const char *s)
{
	size_t n = 0;
	while (s[n])
		n++;
	return n;
}

int bw_strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int bw_strncmp(const char *a, const char *b, size_t n)
{
	while (n && *a && *a == *b) {
		a++;
		b++;
		n--;
	}
	if (!n)
		return 0;
	return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

void bw_strlcpy(char *dst, const char *src, size_t dstsz)
{
	size_t i = 0;
	if (!dstsz)
		return;
	while (i + 1 < dstsz && src[i]) {
		dst[i] = src[i];
		i++;
	}
	dst[i] = '\0';
}

/* ---------- Timer ---------- */
static uint64_t g_cntfrq = 25000000ULL;

void timer_init(void)
{
	uint64_t f = read_cntfrq();
	if (f > 1000000ULL && f < 1000000000ULL)
		g_cntfrq = f;
}

void udelay(uint32_t us)
{
	uint64_t start = read_cntpct();
	uint64_t ticks = ((uint64_t)us * g_cntfrq) / 1000000ULL;
	if (!ticks)
		ticks = 1;
	while ((read_cntpct() - start) < ticks)
		;
}

void mdelay(uint32_t ms)
{
	while (ms--)
		udelay(1000);
}

uint64_t get_time_ms(void)
{
	return (read_cntpct() * 1000ULL) / g_cntfrq;
}

/* ---------- UART0 (PL011 offsets) ---------- */
#define UART_DR		0x04
#define UART_FR		0x14
#define UART_FR_TXFF	(1U << 5)
#define UART_FR_BUSY	(1U << 3)

void uart_putc(char c)
{
	if (c == '\n')
		uart_putc('\r');
	while (mmio_r32(UART0_BASE + UART_FR) & UART_FR_TXFF)
		;
	mmio_w32(UART0_BASE + UART_DR, (uint8_t)c);
}

void uart_puts(const char *s)
{
	while (*s)
		uart_putc(*s++);
}

void uart_flush(void)
{
	uint32_t i;
	for (i = 0; i < 100000; i++) {
		if (!(mmio_r32(UART0_BASE + UART_FR) & UART_FR_BUSY))
			break;
	}
}

struct out_ctx {
	char *buf;
	size_t cap;
	size_t len;
};

static void out_ch(struct out_ctx *ctx, char c)
{
	if (!ctx->buf) {
		uart_putc(c);
		ctx->len++;
	} else {
		if (ctx->len + 1 < ctx->cap)
			ctx->buf[ctx->len] = c;
		ctx->len++;
	}
}

static void fmt_uint(struct out_ctx *ctx, uint64_t val, unsigned base,
		     int width, char pad, int upper)
{
	char tmp[24];
	int i = 0;
	const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

	if (val == 0) {
		tmp[i++] = '0';
	} else {
		while (val) {
			tmp[i++] = digits[val % base];
			val /= base;
		}
	}
	while (i < width)
		tmp[i++] = pad;
	while (i > 0)
		out_ch(ctx, tmp[--i]);
}

static void bvformat(struct out_ctx *ctx, const char *fmt, va_list ap)
{
	while (*fmt) {
		char pad = ' ';
		int width = 0;
		int lcnt = 0;

		if (*fmt != '%') {
			out_ch(ctx, *fmt++);
			continue;
		}
		fmt++;
		if (*fmt == '0') {
			pad = '0';
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9') {
			width = width * 10 + (*fmt - '0');
			fmt++;
		}
		while (*fmt == 'l') {
			lcnt++;
			fmt++;
		}
		switch (*fmt) {
		case '\0':
			return;
		case '%':
			out_ch(ctx, '%');
			break;
		case 'c':
			out_ch(ctx, (char)va_arg(ap, int));
			break;
		case 's': {
			const char *s = va_arg(ap, const char *);
			size_t slen, k;
			if (!s)
				s = "(null)";
			slen = bw_strlen(s);
			for (k = slen; (int)k < width; k++)
				out_ch(ctx, ' ');
			while (*s)
				out_ch(ctx, *s++);
			break;
		}
		case 'd': {
			int64_t v = (lcnt >= 1) ? va_arg(ap, int64_t)
						: (int64_t)va_arg(ap, int);
			if (v < 0) {
				out_ch(ctx, '-');
				v = -v;
				if (width > 0)
					width--;
			}
			fmt_uint(ctx, (uint64_t)v, 10, width, pad, 0);
			break;
		}
		case 'u': {
			uint64_t v = (lcnt >= 1) ? va_arg(ap, uint64_t)
						 : (uint64_t)va_arg(ap, unsigned int);
			fmt_uint(ctx, v, 10, width, pad, 0);
			break;
		}
		case 'x':
		case 'X': {
			uint64_t v = (lcnt >= 1) ? va_arg(ap, uint64_t)
						 : (uint64_t)va_arg(ap, unsigned int);
			fmt_uint(ctx, v, 16, width, pad, *fmt == 'X');
			break;
		}
		case 'p': {
			uint64_t v = (uint64_t)(uintptr_t)va_arg(ap, void *);
			out_ch(ctx, '0');
			out_ch(ctx, 'x');
			fmt_uint(ctx, v, 16, 8, '0', 0);
			break;
		}
		default:
			out_ch(ctx, '%');
			out_ch(ctx, *fmt);
			break;
		}
		fmt++;
	}
}

void bprintf(const char *fmt, ...)
{
	struct out_ctx ctx = { NULL, 0, 0 };
	va_list ap;
	va_start(ap, fmt);
	bvformat(&ctx, fmt, ap);
	va_end(ap);
}

int bsnprintf(char *buf, size_t sz, const char *fmt, ...)
{
	struct out_ctx ctx = { buf, sz, 0 };
	va_list ap;
	va_start(ap, fmt);
	bvformat(&ctx, fmt, ap);
	va_end(ap);
	if (sz > 0) {
		size_t nul = (ctx.len < sz) ? ctx.len : (sz - 1);
		buf[nul] = '\0';
	}
	return (int)ctx.len;
}

int bvsnprintf(char *buf, size_t sz, const char *fmt, va_list ap)
{
	struct out_ctx ctx = { buf, sz, 0 };
	bvformat(&ctx, fmt, ap);
	if (sz > 0) {
		size_t nul = (ctx.len < sz) ? ctx.len : (sz - 1);
		buf[nul] = '\0';
	}
	return (int)ctx.len;
}

/* ---------- GPIO & LEDs (SKD848, ZX279131, direct GPIO, active-low) ---------- */
#define GPIO_DIR(b)		(GPIO_BASE + ((b) * 0x40U) + 0x00U)
#define GPIO_IN_VAL(b)		(GPIO_BASE + ((b) * 0x40U) + 0x14U)
#define GPIO_OUT_SET(b)		(GPIO_BASE + ((b) * 0x40U) + 0x18U)
#define GPIO_OUT_CLR(b)		(GPIO_BASE + ((b) * 0x40U) + 0x1cU)

static void gpio_pinmux_to_gpio(uint32_t gpio)
{
	/* ZX279131 has no pinctrl driver for GPIO pads (PonWrt gpio-zx279131
	 * drives LEDs/keys as plain GPIOs). The ZX279133 PinMux table below
	 * must NOT be applied here: it would write unrelated ZX279131 pinmux
	 * registers with ZX279133 offsets. */
	(void)gpio;
}

static void gpio_set_dir_in(uint32_t pin)
{
	uint32_t b = pin >> 4;
	uint32_t m = 1U << (pin & 15U);
	mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) & ~m);
}

void gpio_init(void)
{
	/* ZX279131: no pinmux rewrite needed; leave eth/PHY lines to boot. */
}

void gpio_config_input(uint32_t pin)
{
	gpio_pinmux_to_gpio(pin);
	gpio_set_dir_in(pin);
}

int gpio_get(uint32_t pin)
{
	uint32_t b = pin >> 4;
	uint32_t m = 1U << (pin & 15U);
	gpio_pinmux_to_gpio(pin);
	return (mmio_r32(GPIO_IN_VAL(b)) & m) ? 1 : 0;
}

int recovery_button_pressed(void)
{
	if (gpio_get(GPIO_BTN_RESET) == 0)
		return (int)GPIO_BTN_RESET;
	return -1;
}

void gpio_set_output(uint32_t pin, int high)
{
	uint32_t b = pin >> 4;
	uint32_t m = 1U << (pin & 15U);
	gpio_pinmux_to_gpio(pin);
	mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) | m);
	if (high)
		mmio_w32(GPIO_OUT_SET(b), m);
	else
		mmio_w32(GPIO_OUT_CLR(b), m);
}

void led_set(uint32_t pin, int on)
{
	/* SKD848 LEDs are active-low direct GPIOs (on = drive low).
	 * Measured 2026-12-24: at Web entry all three pads are still DIR=IN
	 * (dir bit 0), so the DIR bit MUST be set to OUTPUT before the value
	 * write -- writing OUT_SET/OUT_CLR alone (without DIR=OUT) does nothing
	 * on this SoC. Keep DIR + OUT_SET/OUT_CLR order like gpiotest. */
	uint32_t b = pin >> 4;
	uint32_t m = 1U << (pin & 15U);

	mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) | m);
	if (on)
		mmio_w32(GPIO_OUT_CLR(b), m);
	else
		mmio_w32(GPIO_OUT_SET(b), m);
}

/* Interactive LED-pad probe for the WPS lamp: one pad at a time on demand.
 * Console keys: 'n' next pad, 'p' previous, 'l'=set low (on), 'h'=high (off),
 * 'q' quit. Prints "[PROBE] pin=N bank=B bit=K" whenever the pad changes. */
static int probe_pin_next(int cur, const uint32_t *skip, uint32_t nskip)
{
	int pin = cur + 1;
	for (; pin < 96; pin++) {
		uint32_t i;
		int skipit = 0;
		for (i = 0; i < nskip; i++)
			if (skip[i] == (uint32_t)pin) { skipit = 1; break; }
		if (!skipit) return pin;
	}
	return -1;
}

static int probe_pin_prev(int cur, const uint32_t *skip, uint32_t nskip)
{
	int pin = cur - 1;
	for (; pin >= 0; pin--) {
		uint32_t i;
		int skipit = 0;
		for (i = 0; i < nskip; i++)
			if (skip[i] == (uint32_t)pin) { skipit = 1; break; }
		if (!skipit) return pin;
	}
	return -1;
}

static void probe_restore(int pin)
{
	uint32_t b = (uint32_t)pin >> 4, m = 1U << ((uint32_t)pin & 15U);
	mmio_w32(GPIO_OUT_SET(b), m);
	mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) & ~m);
}

/* Wait for one serial byte (non-negative) using the UART0 polled regs. */
int uart_getc_polled(void)
{
	for (;;) {
		uint32_t fr = mmio_r32(UART0_BASE + 0x14);
		if (!(fr & (1U << 4)))
			return (int)(mmio_r32(UART0_BASE + 0x04) & 0xff);
		mdelay(5);
	}
}

/* Key-stepped pad scan for an operator: one pin per key press, drive HIGH
 * (off for active-low lamp) for 1.5 s then back to input. Prints the pin. */
void uart_scan_gpio(void)
{
	uint32_t pin;
	bprintf("[SCAN] key-stepped pad scan: press any key per pin\n");
	for (pin = 1; pin < 96; pin++) {
		uint32_t b = pin >> 4, m = 1U << (pin & 15U);
		if (pin == GPIO_BTN_RESET)
			continue;
		bprintf("[SCAN] next pin=%u (press key)\n", pin);
		(void)uart_getc_polled();
		mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) | m);
		mmio_w32(GPIO_OUT_SET(b), m);
		bprintf("[SCAN] pin=%u HIGH\n", pin);
		mdelay(1500);
		mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) & ~m);
	}
	bprintf("[SCAN] done\n");
}

void led_probe_interactive(const uint32_t *skip, uint32_t nskip)
{
	int cur = -1;

	bprintf("[PROBE] keys: n=next p=prev l=drive low(on) h=drive high(off) q=quit\n");
	for (;;) {
		uint32_t fr = mmio_r32(UART0_BASE + 0x14);
		int c;
		if (fr & (1U << 4)) { mdelay(5); continue; }
		c = (int)(mmio_r32(UART0_BASE + 0x04) & 0xff);
		if (c == 'q') {
			if (cur >= 0) probe_restore(cur);
			bprintf("[PROBE] quit wire\n");
			break;
		}
		if (c == 'n' || c == 'p') {
			int nxt = (c == 'n') ? probe_pin_next(cur, skip, nskip)
				     : probe_pin_prev(cur, skip, nskip);
			if (nxt < 0) {
				bprintf("[PROBE] no more pads\n");
				continue;
			}
			if (cur >= 0) probe_restore(cur);
			cur = nxt;
			bprintf("[PROBE] pin=%d bank=%d bit=%d (driving HIGH=off)\n",
			        cur, cur >> 4, cur & 15);
			mmio_w32(GPIO_DIR((uint32_t)cur >> 4),
				 mmio_r32(GPIO_DIR((uint32_t)cur >> 4)) |
				 (1U << ((uint32_t)cur & 15U)));
			mmio_w32(GPIO_OUT_SET((uint32_t)cur >> 4), 1U << ((uint32_t)cur & 15U));
		} else if ((c == 'l' || c == 'h') && cur >= 0) {
			uint32_t b = (uint32_t)cur >> 4, m = 1U << ((uint32_t)cur & 15U);
			if (c == 'l') mmio_w32(GPIO_OUT_CLR(b), m);
			else mmio_w32(GPIO_OUT_SET(b), m);
			bprintf("[PROBE] pin=%d %s\n", cur, c == 'l' ? "LOW(on)" : "HIGH(off)");
		}
	}
}

/* Diagnostic drive: output mode + raw level (1 = low, 0 = high). */
void led_drive(uint32_t pin, int low)
{
	uint32_t b = pin >> 4, m = 1U << (pin & 15U);
	mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) | m);
	if (low)
		mmio_w32(GPIO_OUT_CLR(b), m);
	else
		mmio_w32(GPIO_OUT_SET(b), m);
}

void led_dbg_dump(uint32_t pin)
{
	uint32_t b = pin >> 4;
	uint32_t m = 1U << (pin & 15U);
	uint32_t dir = mmio_r32(GPIO_DIR(b));
	uint32_t in = mmio_r32(GPIO_IN_VAL(b));
	uint32_t set = mmio_r32(GPIO_OUT_SET(b));
	uint32_t clr = mmio_r32(GPIO_OUT_CLR(b));
	bprintf("[LED] pin=%u bank=%u bit=%u dir=%s in=%s out_set=%s out_clr=%s\n",
	        pin, b, pin & 15U,
	        (dir & m) ? "OUT" : "IN", (in & m) ? "1" : "0",
	        (set & m) ? "1" : "0", (clr & m) ? "1" : "0");
}

/* ZX279133 WDT0 feed (same register semantics as the old U-Boot reset code).
 * zxboot / the previous OS can leave WDT0 armed; without feeding it the
 * board resets itself after its timeout while we sit in the Web server. */
void wdt_feed(void)
{
	uint32_t v;
	mmio_w32(0x14f00034UL, mmio_r32(0x14f00034UL) | 0x3U);
	v = mmio_r32(0x14f09018UL);
	mmio_w32(0x14f09018UL, 0x12340000UL | (v ^ 0x3cU));
}

void soc_reset(void)
{
	bprintf("[SKD848] Rebooting SoC...\n");
	uart_flush();
	mdelay(20);
	/* ZX279131 reset (from vendor U-Boot 0x36cfc-0x36d2c): write
	 * TOPCRM+0x04 = 0x103, then TOPCRM+0x48 = 1 (soft reset trigger).
	 * The +0x204 write used on ZX279132/133 does not exist on ZX279131. */
	mmio_w32(TOPCRM_BASE + 0x04U, 0x103U);
	mmio_w32(TOPCRM_BASE + 0x48U, 1U);
	for (;;)
		mdelay(100);
}

/* ---------- SPIFC + SPI-NAND (ZX279131 SKD848, Micron MT29F2G01) ---------- */
#define SPIFC_START		(SPIFC_BASE + 0x04U)
#define SPIFC_ENABLE		(SPIFC_BASE + 0x08U)
#define SPIFC_FIFO_CTRL		(SPIFC_BASE + 0x0cU)
#define SPIFC_CMD_CFG		(SPIFC_BASE + 0x10U)
#define SPIFC_CMD_ATTR		(SPIFC_BASE + 0x14U)
#define SPIFC_XFER_LEN		(SPIFC_BASE + 0x18U)
#define SPIFC_ADDR		(SPIFC_BASE + 0x1cU)
#define SPIFC_OPCODE		(SPIFC_BASE + 0x20U)
#define SPIFC_INT_RAW		(SPIFC_BASE + 0x2cU)
#define SPIFC_INT_CLR		(SPIFC_BASE + 0x30U)
#define SPIFC_FIFO_STAT		(SPIFC_BASE + 0x34U)
#define SPIFC_FIFO_DATA		(SPIFC_BASE + 0x38U)

#define SPIFC_FIFO_CLR		0x1c440U
#define SPIFC_RX_CNT_MASK	(0x1fU << 8)
#define SPIFC_TX_FREE_MASK	(0x1fU << 16)

int g_nand_raw;   /* full-image restore: bypass per-partition whitelist */
uint32_t g_eth_rx_cnt, g_eth_tx_cnt;

void nand_restore_raw(int enable)
{
	g_nand_raw = enable ? 1 : 0;
}

static void (*s_nand_pump)(void);
static uint32_t s_nand_pump_cnt;
void nand_set_pump(void (*fn)(void))
{
	s_nand_pump = fn;
	s_nand_pump_cnt = 0;
}
static void nand_pump_maybe(void)
{
	if (s_nand_pump && ((++s_nand_pump_cnt & 7U) == 0U))
		s_nand_pump();
}

static int spifc_exec(uint8_t opcode, uint8_t addr_nbytes, uint32_t addr,
		      uint8_t dummy_nbytes, int dir_tx, const uint8_t *tx_buf,
		      uint8_t *rx_buf, uint32_t len)
{
	uint32_t cfg = 0, attr = 0, stat, i;

	if (!(mmio_r32(SPIFC_ENABLE) & 0x2U))
		mmio_w32(SPIFC_ENABLE, mmio_r32(SPIFC_ENABLE) | 0x1U);

	if (addr_nbytes) {
		cfg |= (1U << 4);
		attr |= ((uint32_t)(addr_nbytes - 1U) & 0x3U) << 5;
	}
	if (dummy_nbytes) {
		cfg |= (1U << 2);
		attr |= ((uint32_t)dummy_nbytes & 0x3fU) << 12;
	}
	if (len)
		cfg |= dir_tx ? (1U << 0) : (1U << 1);

	mmio_w32(SPIFC_CMD_ATTR, attr);
	mmio_w32(SPIFC_XFER_LEN, len ? (len - 1U) : 0U);
	mmio_w32(SPIFC_ADDR, addr);
	mmio_w32(SPIFC_OPCODE, opcode);
	mmio_w32(SPIFC_CMD_CFG, cfg);

	mmio_w32(SPIFC_FIFO_CTRL, mmio_r32(SPIFC_FIFO_CTRL) | SPIFC_FIFO_CLR);
	mmio_w32(SPIFC_INT_CLR, 0x3fU);
	mmio_w32(SPIFC_START, mmio_r32(SPIFC_START) | 0x1U);

	if (len) {
		uint32_t words = len >> 2;
		uint32_t rem = len & 3U;
		if (!dir_tx) {
			for (i = 0; i < words; i++) {
				uint32_t t = 500000U;
				while (!(mmio_r32(SPIFC_FIFO_STAT) & SPIFC_RX_CNT_MASK)) {
					if (!--t)
						return -1;
				}
				le32_w(rx_buf + (i << 2), mmio_r32(SPIFC_FIFO_DATA));
			}
			if (rem) {
				uint32_t t = 500000U;
				uint32_t w;
				while (!(mmio_r32(SPIFC_FIFO_STAT) & SPIFC_RX_CNT_MASK)) {
					if (!--t)
						return -1;
				}
				w = mmio_r32(SPIFC_FIFO_DATA);
				bw_memcpy(rx_buf + (words << 2), &w, rem);
			}
		} else {
			for (i = 0; i < words; i++) {
				uint32_t t = 500000U;
				while (!(mmio_r32(SPIFC_FIFO_STAT) & SPIFC_TX_FREE_MASK)) {
					if (!--t)
						return -1;
				}
				mmio_w32(SPIFC_FIFO_DATA, le32_r(tx_buf + (i << 2)));
			}
			if (rem) {
				uint32_t t = 500000U;
				uint32_t w = 0xffffffffU;
				while (!(mmio_r32(SPIFC_FIFO_STAT) & SPIFC_TX_FREE_MASK)) {
					if (!--t)
						return -1;
				}
				bw_memcpy(&w, tx_buf + (words << 2), rem);
				mmio_w32(SPIFC_FIFO_DATA, w);
			}
		}
	}

	for (i = 0; i < 1000000U; i++) {
		stat = mmio_r32(SPIFC_INT_RAW);
		if (stat & 0x1U)
			return 0;
	}
	return -1;
}

static int spinand_get_feature(uint8_t reg, uint8_t *val)
{
	return spifc_exec(0x0f, 1, reg, 0, 0, NULL, val, 1);
}

static int spinand_set_feature(uint8_t reg, uint8_t val)
{
	return spifc_exec(0x1f, 1, reg, 0, 1, &val, NULL, 1);
}

static int spinand_write_enable(void)
{
	return spifc_exec(0x06, 0, 0, 0, 0, NULL, NULL, 0);
}

static int spinand_wait_ready(uint8_t *status_out)
{
	uint8_t st = 0;
	uint32_t i;
	for (i = 0; i < 200000U; i++) {
		if (spinand_get_feature(0xc0, &st) != 0)
			return -1;
		if (!(st & 0x01U)) {
			if (status_out)
				*status_out = st;
			return 0;
		}
		udelay(5);
	}
	return -1;
}

static int spinand_load_page_to_cache(uint32_t page_idx, uint8_t *status_out)
{
	if (spifc_exec(0x13, 3, page_idx, 0, 0, NULL, NULL, 0) != 0)
		return -1;
	return spinand_wait_ready(status_out);
}

static int is_writable_block(uint32_t block)
{
	const struct loader_board *bd = board_get();
	if (block >= NAND_TOTAL_BLOCKS)
		return 0;
	if (g_nand_raw)
		return 1;
	/* env block (single 128 KiB block at mtd1+0x180000) */
	if (block >= SKD848_ENV_REGION_PHYS / NAND_BLOCK_SIZE &&
	    block < (SKD848_ENV_REGION_PHYS + SKD848_ENV_REGION_SIZE) / NAND_BLOCK_SIZE)
		return 1;
	/* loader slot in others (mtd7) free area at 0x4300000 */
	if (block >= bd->loader_phys / NAND_BLOCK_SIZE &&
	    block < (bd->loader_phys + bd->loader_max) / NAND_BLOCK_SIZE)
		return 1;
	/* kernel1 (system FIT slot) */
	if (block >= 0x02200000U / NAND_BLOCK_SIZE &&
	    block <  0x04200000U / NAND_BLOCK_SIZE)
		return 1;
	/* provisional OpenWrt/PonWrt UBI spans */
	if (block >= SKD848_UBI0_START_BLK &&
	    block <  SKD848_UBI0_START_BLK + SKD848_UBI0_NR_BLKS)
		return 1;
	if (block >= SKD848_UBI1_START_BLK &&
	    block <  SKD848_UBI1_START_BLK + SKD848_UBI1_NR_BLKS)
		return 1;
	return 0;
}

static uint8_t g_nand_mfr;
static uint8_t g_nand_2plane;

static int is_two_plane_spinand(const uint8_t id[4])
{
	switch (id[0]) {
	case 0x2cU: /* Micron / ESMT M79A */
		return id[1] == 0x24U || id[1] == 0x25U ||
		       id[1] == 0x36U || id[1] == 0x9fU;
	case 0xc2U: /* Macronix */
		return id[1] == 0x20U || id[1] == 0x22U ||
		       id[1] == 0x24U || id[1] == 0xa0U ||
		       id[1] == 0xa4U;
	case 0x01U: /* SkyHigh */
		return id[1] == 0x25U || id[1] == 0x35U;
	case 0xe5U: /* Dosilicon */
		return id[1] == 0x72U || id[1] == 0x22U;
	case 0xbaU: /* Zetta */
		return id[1] == 0x72U;
	case 0xefU: /* Winbond W25N04KV */
		return id[1] == 0xaaU && id[2] == 0x23U;
	default:
		return 0;
	}
}

static inline uint32_t spinand_col(uint32_t block, uint32_t col)
{
	return g_nand_2plane ? (col | ((block & 1U) << 12)) : col;
}

int nand_init(uint8_t id_out[4])
{
	uint8_t cfg = 0;
	uint8_t need = 0x10U;

	/* ZX279131 SPIFC wclk/pclk gates: LSP0CRPM+0x3c bits 6/7 */
	mmio_w32(LSP0CRPM_BASE + 0x3cU, mmio_r32(LSP0CRPM_BASE + 0x3cU) | 0xc0U);
	udelay(10);

	bw_memset(id_out, 0, 4);
	if (spifc_exec(0x9f, 1, 0x00, 0, 0, NULL, id_out, 3) != 0)
		return -1;
	if (id_out[0] == 0x00U || id_out[0] == 0xffU) {
		if (spifc_exec(0x9f, 0, 0, 1, 0, NULL, id_out, 3) != 0)
			return -1;
	}
	g_nand_mfr = id_out[0];
	g_nand_2plane = (uint8_t)is_two_plane_spinand(id_out);
	if (g_nand_2plane)
		bprintf("[NAND] 2-plane SPI-NAND mode enabled (id=%02x %02x)\n",
			id_out[0], id_out[1]);

	/* Unlock all blocks & ensure internal ECC is enabled */
	if (id_out[0] == 0x01U && spinand_set_feature(0xa0, 0x02) != 0)
		return -1;
	if (spinand_set_feature(0xa0, 0x00) != 0)
		return -1;
	if (spinand_get_feature(0xb0, &cfg) != 0)
		return -1;
	if (id_out[0] == 0xefU)
		need = 0x18U;
	if ((cfg & need) != need)
		spinand_set_feature(0xb0, cfg | need);

	return 0;
}

int nand_block_is_bad(uint32_t block)
{
	uint8_t oob[4];
	uint32_t p;

	if (block >= NAND_TOTAL_BLOCKS)
		return 1;

	/* Check first 2 pages of the block for factory bad block marker */
	for (p = 0; p < 2; p++) {
		uint32_t page_idx = block * NAND_PAGES_PER_BLK + p;
		if (spinand_load_page_to_cache(page_idx, NULL) != 0)
			return 1;
		if (spifc_exec(0x03, 2, spinand_col(block, NAND_PAGE_SIZE), 1, 0, NULL, oob, 2) != 0)
			return 1;
		if (oob[0] != 0xffU)
			return 1;
	}
	return 0;
}

int nand_read_page(uint32_t block, uint32_t page, uint8_t *buf)
{
	uint8_t st = 0;
	uint32_t page_idx;

	if (block >= NAND_TOTAL_BLOCKS || page >= NAND_PAGES_PER_BLK)
		return -1;
	nand_pump_maybe();

	page_idx = block * NAND_PAGES_PER_BLK + page;
	if (spinand_load_page_to_cache(page_idx, &st) != 0)
		return -1;
	if (g_nand_mfr == 0x2cU) {
		if ((st & 0x70U) == 0x20U)
			bprintf("[NAND] warn: uncorrectable ECC blk=%u pg=%u st=0x%02x\n",
				block, page, st);
	} else if (g_nand_mfr == 0x01U) {
		if ((st & 0x30U) == 0x30U)
			bprintf("[NAND] warn: uncorrectable ECC blk=%u pg=%u st=0x%02x\n",
				block, page, st);
	} else if ((st & 0x30U) == 0x20U) {
		bprintf("[NAND] warn: uncorrectable ECC blk=%u pg=%u st=0x%02x\n",
			block, page, st);
	}

	return spifc_exec(0x03, 2, spinand_col(block, 0U), 1, 0, NULL, buf, NAND_PAGE_SIZE);
}

int nand_erase_block(uint32_t block)
{
	uint8_t st = 0;
	uint32_t row_addr;

	if (block >= NAND_TOTAL_BLOCKS || nand_block_is_bad(block))
		return -1;
	if (!is_writable_block(block)) {
		bprintf("[NAND] REFUSE erase on protected blk=%u!\n", block);
		return -1;
	}
	nand_pump_maybe();

	row_addr = block * NAND_PAGES_PER_BLK;
	if (spinand_write_enable() != 0)
		return -1;
	if (spifc_exec(0xd8, 3, row_addr, 0, 0, NULL, NULL, 0) != 0)
		return -1;
	if (spinand_wait_ready(&st) != 0)
		return -1;
	if (st & 0x04U) {
		bprintf("[NAND] E_FAIL blk=%u st=0x%02x\n", block, st);
		return -1;
	}
	return 0;
}

int nand_write_page(uint32_t block, uint32_t page, const uint8_t *buf)
{
	uint8_t st = 0;
	uint32_t row_addr;

	if (block >= NAND_TOTAL_BLOCKS || page >= NAND_PAGES_PER_BLK) {
		bprintf("[NAND] REFUSE write on protected blk=%u pg=%u!\n", block, page);
		return -1;
	}
	if (!is_writable_block(block)) {
		bprintf("[NAND] REFUSE write on protected blk=%u pg=%u!\n", block, page);
		return -1;
	}
	nand_pump_maybe();

	row_addr = block * NAND_PAGES_PER_BLK + page;
	if (spinand_write_enable() != 0)
		return -1;
	if (spifc_exec(0x02, 2, spinand_col(block, 0U), 0, 1, buf, NULL, NAND_PAGE_SIZE) != 0)
		return -1;
	if (spifc_exec(0x10, 3, row_addr, 0, 0, NULL, NULL, 0) != 0)
		return -1;
	if (spinand_wait_ready(&st) != 0)
		return -1;
	if (st & 0x08U) {
		bprintf("[NAND] P_FAIL blk=%u pg=%u st=0x%02x\n", block, page, st);
		return -1;
	}
	return 0;
}

/* ---- SKD848 env block: ONE 128 KiB block at mtd1+0x180000, 4-byte LE
 * CRC32 over the remaining 131068 bytes (blocks 13..15 stay 0xFF). ---- */
static int skd_env_read(uint8_t *buf)
{
	uint32_t blk0 = SKD848_ENV_REGION_PHYS / NAND_BLOCK_SIZE;
	uint32_t pg;

	for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
		if (nand_read_page(blk0, pg, buf + pg * NAND_PAGE_SIZE) != 0)
			return -1;
	}
	if (le32_r(buf) != crc32_ieee(buf + 4, SKD848_ENV_REGION_SIZE - 4))
		return -1;
	return 0;
}

int skd848_env_get_bootcmd(char *out, uint32_t outlen)
{
	static uint8_t env[SKD848_ENV_REGION_SIZE];
	uint32_t p = SKD848_ENV_HDR_LEN, n = SKD848_ENV_REGION_SIZE;

	if (skd_env_read(env) != 0)
		return -1;
	while (p < n && env[p]) {
		uint32_t e = p;
		while (e < n && env[e]) e++;
		if (!bw_memcmp(env + p, "bootcmd=", 8)) {
			uint32_t l = e - (p + 8);
			if (l >= outlen) l = outlen - 1;
			bw_memcpy(out, env + p + 8, l);
			out[l] = 0;
			return 0;
		}
		p = e + 1;
	}
	return -1;
}

int skd848_env_set_bootcmd(const char *cmd, char *err, uint32_t errlen)
{
	static uint8_t in[SKD848_ENV_REGION_SIZE];
	static uint8_t out[SKD848_ENV_REGION_SIZE];
	uint32_t p, outpos, n = SKD848_ENV_REGION_SIZE;
	uint32_t blk0 = SKD848_ENV_REGION_PHYS / NAND_BLOCK_SIZE;
	uint32_t pg;
	int found = 0;

	if (skd_env_read(in) != 0) {
		bsnprintf(err, errlen, "env CRC 校验失败");
		return -1;
	}
	bw_memset(out, 0, sizeof(out));
	outpos = SKD848_ENV_HDR_LEN;
	p = SKD848_ENV_HDR_LEN;
	while (p < n && in[p]) {
		uint32_t s = p, e = p;
		while (e < n && in[e]) e++;
		if (!bw_memcmp(in + s, "bootcmd=", 8)) {
			uint32_t cl = (uint32_t)bw_strlen(cmd);
			bw_memcpy(out + outpos, "bootcmd=", 8); outpos += 8;
			bw_memcpy(out + outpos, cmd, cl); outpos += cl;
			out[outpos++] = 0;
			found = 1;
		} else {
			uint32_t l = e - s + 1;
			if (outpos + l >= n - 1) l = n - 1 - outpos;
			bw_memcpy(out + outpos, in + s, l);
			outpos += l;
		}
		p = e + 1;
	}
	if (!found) {
		uint32_t cl = (uint32_t)bw_strlen(cmd);
		if (outpos + 8 + cl + 1 >= n) {
			bsnprintf(err, errlen, "env 空间不足");
			return -1;
		}
		bw_memcpy(out + outpos, "bootcmd=", 8); outpos += 8;
		bw_memcpy(out + outpos, cmd, cl); outpos += cl;
		out[outpos++] = 0;
	}
	out[outpos] = 0;
	le32_w(out, crc32_ieee(out + 4, SKD848_ENV_REGION_SIZE - 4));

	if (nand_erase_block(blk0) != 0) {
		bsnprintf(err, errlen, "擦除 env 块 %u 失败", blk0);
		return -1;
	}
	for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
		if (nand_write_page(blk0, pg, out + pg * NAND_PAGE_SIZE) != 0) {
			bsnprintf(err, errlen, "写 env 失败 blk=%u pg=%u", blk0, pg);
			return -1;
		}
	}
	for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
		uint32_t off = pg * NAND_PAGE_SIZE;
		if (nand_read_page(blk0, pg, in + off) != 0 ||
		    bw_memcmp(in + off, out + off, NAND_PAGE_SIZE) != 0) {
			bsnprintf(err, errlen, "env 读回校验失败 blk=%u pg=%u", blk0, pg);
			return -1;
		}
	}
	return 0;
}

/* SKD848 factory partition table (256 MiB, 128 KiB blocks). */
static const struct mtd_info_entry g_mtd_table_skd848[] = {
	{ "boot",           0x0000000U, 0x0200000U },
	{ "loader",         0x4300000U, 0x0100000U },
	{ "kernel0",        0x0200000U, 0x2000000U },
	{ "kernel1",        0x2200000U, 0x2000000U },
	{ "others",         0x4200000U, 0x0600000U },
	{ "parameter tags", 0x4800000U, 0x0400000U },
	{ "usercfg",        0x4c00000U, 0x0800000U },
	{ "middleware",     0x5400000U, 0x0400000U },
	{ "wlan",           0x5800000U, 0x0400000U },
	{ "phoneapp",       0x5c00000U, 0x0200000U },
	{ "phoneapp1",      0x5e00000U, 0x0200000U },
	{ "osgi",           0x6000000U, 0x1e00000U },
	{ "osgi1",          0x7e00000U, 0x1e00000U },
	{ "plugin_data",    0x9c00000U, 0x6000000U },
	{ "awifi",          0xfc00000U, 0x0400000U },
};

const struct mtd_info_entry *get_mtd_table(uint32_t *count)
{
	if (count)
		*count = sizeof(g_mtd_table_skd848) / sizeof(g_mtd_table_skd848[0]);
	return g_mtd_table_skd848;
}

int hw_is_f7610m0(void) { return 0; }
int hw_is_hx5_fm1pro(void) { return 0; }
int hw_is_g7611v2(void) { return 0; }
int hw_is_g7715v5(void) { return 0; }
int hw_is_g7615_ct(void) { return 0; }
const char *hw_get_model_name(void) { return "SKD848"; }

int nand_read_mtd_range(uint32_t mtd_idx, uint32_t offset, uint8_t *out, uint32_t len)
{
	static uint8_t page_buf[NAND_PAGE_SIZE];
	uint32_t cnt = 0;
	const struct mtd_info_entry *tbl = get_mtd_table(&cnt);
	uint32_t start_blk, end_blk, cur_blk;
	uint32_t logical_off = 0, copied = 0;

	if (mtd_idx >= cnt || offset + len > tbl[mtd_idx].size)
		return -1;
	start_blk = tbl[mtd_idx].offset / NAND_BLOCK_SIZE;
	end_blk = (tbl[mtd_idx].offset + tbl[mtd_idx].size) / NAND_BLOCK_SIZE;
	for (cur_blk = start_blk; cur_blk < end_blk && copied < len; cur_blk++) {
		uint32_t pg;
		if (nand_block_is_bad(cur_blk))
			continue;
		if (logical_off + NAND_BLOCK_SIZE <= offset) {
			logical_off += NAND_BLOCK_SIZE;
			continue;
		}
		for (pg = 0; pg < NAND_PAGES_PER_BLK && copied < len; pg++) {
			uint32_t pg_off = logical_off + pg * NAND_PAGE_SIZE;
			uint32_t in_pg = 0, take;
			if (pg_off + NAND_PAGE_SIZE <= offset)
				continue;
			if (nand_read_page(cur_blk, pg, page_buf) != 0)
				return -1;
			if (offset > pg_off)
				in_pg = offset - pg_off;
			take = NAND_PAGE_SIZE - in_pg;
			if (take > len - copied)
				take = len - copied;
			bw_memcpy(out + copied, page_buf + in_pg, take);
			copied += take;
		}
		logical_off += NAND_BLOCK_SIZE;
	}
	return (copied == len) ? 0 : -1;
}
uint32_t crc32_ubi_raw(uint32_t init, const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t crc = init;
	size_t i;
	int b;

	for (i = 0; i < len; i++) {
		crc ^= p[i];
		for (b = 0; b < 8; b++)
			crc = (crc & 1U) ? ((crc >> 1) ^ 0xedb88320U) : (crc >> 1);
	}
	return crc;
}

uint32_t crc32_ieee(const void *data, size_t len)
{
	return crc32_ubi_raw(0xffffffffU, data, len) ^ 0xffffffffU;
}

static inline uint32_t sha1_rol32(uint32_t v, unsigned n)
{
	return (v << n) | (v >> (32U - n));
}

static void sha1_transform(uint32_t state[5], const uint8_t block[64])
{
	uint32_t w[80];
	uint32_t a, b, c, d, e;
	unsigned i;

	for (i = 0; i < 16U; i++)
		w[i] = be32_r(block + i * 4U);
	for (i = 16U; i < 80U; i++)
		w[i] = sha1_rol32(w[i - 3U] ^ w[i - 8U] ^ w[i - 14U] ^ w[i - 16U], 1U);

	a = state[0];
	b = state[1];
	c = state[2];
	d = state[3];
	e = state[4];

	for (i = 0; i < 80U; i++) {
		uint32_t f, k, tmp;
		if (i < 20U) {
			f = (b & c) | ((~b) & d);
			k = 0x5a827999U;
		} else if (i < 40U) {
			f = b ^ c ^ d;
			k = 0x6ed9eba1U;
		} else if (i < 60U) {
			f = (b & c) | (b & d) | (c & d);
			k = 0x8f1bbcdcU;
		} else {
			f = b ^ c ^ d;
			k = 0xca62c1d6U;
		}
		tmp = sha1_rol32(a, 5U) + f + e + k + w[i];
		e = d;
		d = c;
		c = sha1_rol32(b, 30U);
		b = a;
		a = tmp;
	}

	state[0] += a;
	state[1] += b;
	state[2] += c;
	state[3] += d;
	state[4] += e;
}

void sha1_sum(const void *data, size_t len, uint8_t out[20])
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t state[5] = {
		0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U, 0xc3d2e1f0U
	};
	uint8_t blk[64];
	size_t rem = len;
	uint64_t bitlen = (uint64_t)len * 8ULL;
	unsigned i;

	while (rem >= 64U) {
		sha1_transform(state, p);
		p += 64U;
		rem -= 64U;
	}

	bw_memset(blk, 0, sizeof(blk));
	if (rem)
		bw_memcpy(blk, p, rem);
	blk[rem] = 0x80U;
	if (rem >= 56U) {
		sha1_transform(state, blk);
		bw_memset(blk, 0, sizeof(blk));
	}
	for (i = 0; i < 8U; i++)
		blk[56U + i] = (uint8_t)(bitlen >> (56U - i * 8U));
	sha1_transform(state, blk);

	for (i = 0; i < 5U; i++)
		be32_w(out + i * 4U, state[i]);
}

/* ---------- SPIFC + SPI-NAND ---------- */
#define SPIFC_START		(SPIFC_BASE + 0x04U)
#define SPIFC_ENABLE		(SPIFC_BASE + 0x08U)
#define SPIFC_FIFO_CTRL		(SPIFC_BASE + 0x0cU)
#define SPIFC_CMD_CFG		(SPIFC_BASE + 0x10U)
#define SPIFC_CMD_ATTR		(SPIFC_BASE + 0x14U)
#define SPIFC_XFER_LEN		(SPIFC_BASE + 0x18U)
#define SPIFC_ADDR		(SPIFC_BASE + 0x1cU)
#define SPIFC_OPCODE		(SPIFC_BASE + 0x20U)
#define SPIFC_INT_RAW		(SPIFC_BASE + 0x2cU)
#define SPIFC_INT_CLR		(SPIFC_BASE + 0x30U)
#define SPIFC_FIFO_STAT		(SPIFC_BASE + 0x34U)
#define SPIFC_FIFO_DATA		(SPIFC_BASE + 0x38U)

#define SPIFC_FIFO_CLR		0x1c440U
#define SPIFC_RX_CNT_MASK	(0x1fU << 8)
#define SPIFC_TX_FREE_MASK	(0x1fU << 16)

