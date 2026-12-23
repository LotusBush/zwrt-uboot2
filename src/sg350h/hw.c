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

/* ---------- GPIO & LEDs (SG350H, ZX279133, direct GPIO, active-low) ---------- */
#define GPIO_DIR(b)		(GPIO_BASE + ((b) * 0x40U) + 0x00U)
#define GPIO_IN_VAL(b)		(GPIO_BASE + ((b) * 0x40U) + 0x14U)
#define GPIO_OUT_SET(b)		(GPIO_BASE + ((b) * 0x40U) + 0x18U)
#define GPIO_OUT_CLR(b)		(GPIO_BASE + ((b) * 0x40U) + 0x1cU)

struct zx_gpio_mux_range { uint8_t start, count, value; };
static const struct { uint8_t count, width; } zx_mux_ranges[6][6] = {
	{ {5,3}, {1,2}, {2,1}, {2,2}, {2,1}, {3,2} },
	{ {2,3}, {3,2}, {3,3}, {2,2} },
	{ {2,2}, {7,1}, {2,2}, {1,3}, {6,1} },
	{ {6,3}, {7,2} },
	{ {2,2}, {8,1} },
	{ {4,2} },
};
static const uint8_t zx_mux_range_counts[6] = { 6, 4, 5, 2, 2, 1 };
static const struct zx_gpio_mux_range zx_gpio_mux_ranges[] = {
	{0,5,3}, {5,3,1}, {8,2,3}, {10,2,1}, {12,2,3}, {14,1,1},
	{15,2,3}, {17,2,1}, {19,4,3}, {23,1,1}, {24,1,2}, {25,2,3},
	{27,7,1}, {34,2,2}, {36,1,3}, {37,6,1}, {43,6,3}, {49,2,2},
	{51,1,1}, {52,4,2}, {56,2,2}, {58,8,1}, {66,1,3}, {67,1,2},
	{68,2,3},
};
static const uint8_t zx_gpio_ranges[][3] = {
	{0,14,1}, {1,0,14}, {15,15,1}, {16,16,9}, {25,66,4},
	{29,25,3}, {32,28,16}, {48,44,16}, {64,60,6},
};

static void gpio_pinmux_to_gpio(uint32_t gpio)
{
	uint32_t i, bank, r, entry, offset = 0, shift = 0, idx = 0;
	uint8_t width = 0;
	int pin = -1;

	for (i = 0; i < sizeof(zx_gpio_ranges) / sizeof(zx_gpio_ranges[0]); i++) {
		if (gpio >= zx_gpio_ranges[i][0] &&
		    gpio < (uint32_t)zx_gpio_ranges[i][0] + zx_gpio_ranges[i][2]) {
			pin = (int)(zx_gpio_ranges[i][1] + (gpio - zx_gpio_ranges[i][0]));
			break;
		}
	}
	if (pin < 0 || pin >= 70)
		return;
	for (bank = 0; bank < 6; bank++) {
		shift = 0;
		for (r = 0; r < zx_mux_range_counts[bank]; r++) {
			for (entry = 0; entry < zx_mux_ranges[bank][r].count; entry++, idx++) {
				if (idx == (uint32_t)pin) {
					offset = bank * 4U;
					shift += entry * zx_mux_ranges[bank][r].width;
					width = zx_mux_ranges[bank][r].width;
					goto found;
				}
			}
			shift += zx_mux_ranges[bank][r].count * zx_mux_ranges[bank][r].width;
		}
	}
	return;
found:
	{
		uint32_t val = 0, reg, mask;
		for (i = 0; i < sizeof(zx_gpio_mux_ranges) / sizeof(zx_gpio_mux_ranges[0]); i++) {
			if (pin >= zx_gpio_mux_ranges[i].start &&
			    pin < (uint32_t)zx_gpio_mux_ranges[i].start + zx_gpio_mux_ranges[i].count) {
				val = zx_gpio_mux_ranges[i].value;
				break;
			}
		}
		if (!width)
			return;
		mask = ((1U << width) - 1U) << shift;
		reg = PINMUX1_BASE + offset;
		mmio_w32(reg, (mmio_r32(reg) & ~mask) | (val << shift));
	}
}

static void gpio_set_dir_in(uint32_t pin)
{
	uint32_t b = pin >> 4;
	uint32_t m = 1U << (pin & 15U);
	mmio_w32(GPIO_DIR(b), mmio_r32(GPIO_DIR(b)) & ~m);
}

void gpio_init(void)
{
	/* Do not rewrite global PinMux1: SG350H leaves eth/PHY lines to the
	 * bootloader; each used GPIO pad is muxed on demand. */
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
	/* SG350H LEDs are active-low direct GPIOs. */
	gpio_set_output(pin, on ? 0 : 1);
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
	bprintf("[SG350H] Rebooting SoC...\n");
	uart_flush();
	mdelay(20);
	mmio_w32(TOPCRM_BASE + 0x204U, 1U);
	for (;;)
		mdelay(100);
}

/* ---------- Denali parallel NAND (ZX279133 SG350H, PIO/INDEX_ADDR) ---------- */
#define DENALI_REG_BASE		0x01000000UL
#define DENALI_HOST_BASE	0x01080000UL

#define DENALI_MAP01		(1U << 26)
#define DENALI_MAP10		(2U << 26)
#define DENALI_MAP11		(3U << 26)
#define DENALI_MAP11_CMD	(DENALI_MAP11 | 0U)
#define DENALI_MAP11_ADDR	(DENALI_MAP11 | 1U)
#define DENALI_MAP11_DATA	(DENALI_MAP11 | 2U)
#define DENALI_ERASE_CMD	0x01U

/* Denali registers (subset used here) */
#define D_DEVICE_RESET		0x000
#define D_TRANSFER_SPARE_REG	0x010
#define D_RB_PIN_ENABLED	0x060
#define D_ECC_ENABLE		0x0e0
#define D_GLOBAL_INT_ENABLE	0x0f0
#define D_PAGES_PER_BLOCK	0x150
#define D_DEVICE_WIDTH		0x160
#define D_DEVICE_MAIN_AREA_SIZE	0x170
#define D_DEVICE_SPARE_AREA_SIZE 0x180
#define D_TWO_ROW_ADDR_CYCLES	0x190
#define D_ECC_CORRECTION	0x1b0
#define D_SPARE_AREA_SKIP_BYTES	0x230
#define D_DEVICES_CONNECTED	0x250
#define D_FEATURES		0x3f0
#define D_INTR_STATUS(b)	(0x410 + (b) * 0x50)
#define D_CFG_DATA_BLOCK_SIZE	0x6b0
#define D_CFG_LAST_DATA_BLOCK_SIZE 0x6c0
#define D_CFG_NUM_DATA_BLOCKS	0x6d0

#define D_DMA_ENABLE		0x700
#define D_INTR__DMA_CMD_COMP	(1U << 2)
#define D_INTR__PROGRAM_FAIL	(1U << 4)
#define D_INTR__ERASE_FAIL	(1U << 5)
#define D_INTR__PROGRAM_COMP	(1U << 7)
#define D_INTR__ERASE_COMP	(1U << 8)
#define D_INTR__INT_ACT		(1U << 12)
#define D_FEATURES__INDEX_ADDR	(1U << 11)

static uint32_t g_dn_pages_per_blk = 64U;
static uint32_t g_dn_page_size = 2048U;
static uint32_t g_dn_oob_size = 64U;
static uint32_t g_dn_oob_skip = 2U;
static uint32_t g_dn_ecc_strength = 4U;
static uint32_t g_dn_ecc_step = 512U;
static uint32_t g_dn_ecc_bytes = 8U;
static uint32_t g_dn_row3;
static uint32_t g_dn_indexed = 1U;
static uint32_t g_dn_geom_saved[10];

static inline uint32_t dn_reg_r(uint32_t off) { return mmio_r32(DENALI_REG_BASE + off); }
static inline void dn_reg_w(uint32_t off, uint32_t v) { mmio_w32(DENALI_REG_BASE + off, v); }
static inline uint32_t dn_host_r(uint32_t addr)
{
	mmio_w32(DENALI_HOST_BASE + 0x00U, addr);
	return mmio_r32(DENALI_HOST_BASE + 0x10U);
}
static inline void dn_host_w(uint32_t addr, uint32_t val)
{
	mmio_w32(DENALI_HOST_BASE + 0x00U, addr);
	mmio_w32(DENALI_HOST_BASE + 0x10U, val);
}
static inline uint32_t dn_idx_r(uint32_t addr) { return mmio_r32(DENALI_REG_BASE + 0x10U + (addr & 0x10U)); }

static void dn_irq_clear(void)
{
	uint32_t st = dn_reg_r(D_INTR_STATUS(0));
	if (st)
		dn_reg_w(D_INTR_STATUS(0), st);
}

static uint32_t dn_wait_irq(uint32_t mask, uint32_t timeout_us)
{
	uint32_t acc = 0;
	while (timeout_us--) {
		uint32_t st = dn_reg_r(D_INTR_STATUS(0));
		if (st) {
			dn_reg_w(D_INTR_STATUS(0), st);
			acc |= st;
			if (acc & mask)
				return acc;
		}
		udelay(1);
	}
	return acc;
}

static void dn_cmd(uint8_t cmd)
{
	dn_host_w(DENALI_MAP11_CMD, cmd);
}
static void dn_addr(uint8_t a)
{
	dn_host_w(DENALI_MAP11_ADDR, a);
}
static void dn_read_data(uint8_t *buf, uint32_t len)
{
	uint32_t i;
	for (i = 0; i < len; i++)
		buf[i] = (uint8_t)dn_host_r(DENALI_MAP11_DATA);
}
static void dn_write_data(const uint8_t *buf, uint32_t len)
{
	uint32_t i;
	for (i = 0; i < len; i++)
		dn_host_w(DENALI_MAP11_DATA, buf[i]);
}

/* Standard NAND READ0 sequence (large page: 2 column cycles, 2/3 row cycles). */
static int dn_issue_read(uint32_t page, uint32_t col)
{
	dn_irq_clear();
	dn_cmd(0x00);
	dn_addr((uint8_t)(col & 0xff));
	dn_addr((uint8_t)((col >> 8) & 0xff));
	dn_addr((uint8_t)(page & 0xff));
	dn_addr((uint8_t)((page >> 8) & 0xff));
	if (g_dn_row3)
		dn_addr((uint8_t)((page >> 16) & 0xff));
	dn_cmd(0x30);
	if (!(dn_wait_irq(D_INTR__INT_ACT, 1000000U) & D_INTR__INT_ACT))
		return -1;
	return 0;
}

int nand_init(uint8_t id_out[4])
{
	uint32_t f = dn_reg_r(D_FEATURES);
	uint32_t i;

	g_dn_indexed = (f & D_FEATURES__INDEX_ADDR) ? 1U : 0U;
	g_dn_pages_per_blk = dn_reg_r(D_PAGES_PER_BLOCK) & 0xffffU;
	g_dn_page_size = dn_reg_r(D_DEVICE_MAIN_AREA_SIZE) & 0xffffU;
	g_dn_oob_size = dn_reg_r(D_DEVICE_SPARE_AREA_SIZE) & 0xffffU;
	g_dn_oob_skip = dn_reg_r(D_SPARE_AREA_SKIP_BYTES) & 0xffU;
	g_dn_ecc_strength = dn_reg_r(D_ECC_CORRECTION) & 0x1fU;
	g_dn_ecc_step = dn_reg_r(D_CFG_DATA_BLOCK_SIZE) & 0xffffU;
	g_dn_row3 = (dn_reg_r(D_TWO_ROW_ADDR_CYCLES) & 1U) ? 0U : 1U;

	if (!g_dn_pages_per_blk) g_dn_pages_per_blk = 64U;
	if (g_dn_page_size != 2048U) g_dn_page_size = 2048U;
	if (!g_dn_oob_size) g_dn_oob_size = 64U;
	if (!g_dn_oob_skip) g_dn_oob_skip = 2U;
	if (!g_dn_ecc_step) g_dn_ecc_step = 512U;
	if (g_dn_ecc_strength != 4U && g_dn_ecc_strength != 8U)
		g_dn_ecc_strength = 4U;
	/* BCH bytes = ceil(strength * fls(step*8) / 16) * 2 */
	{
		uint32_t bits = g_dn_ecc_step * 8U, fls = 0;
		while (bits) { fls++; bits >>= 1; }
		g_dn_ecc_bytes = ((g_dn_ecc_strength * fls + 15U) / 16U) * 2U;
	}
	/* Snapshot geometry words so writes can restore them without changing timing. */
	g_dn_geom_saved[0] = dn_reg_r(D_ECC_CORRECTION);
	g_dn_geom_saved[1] = dn_reg_r(D_PAGES_PER_BLOCK);
	g_dn_geom_saved[2] = dn_reg_r(D_DEVICE_WIDTH);
	g_dn_geom_saved[3] = dn_reg_r(D_TWO_ROW_ADDR_CYCLES);
	g_dn_geom_saved[4] = dn_reg_r(D_DEVICE_MAIN_AREA_SIZE);
	g_dn_geom_saved[5] = dn_reg_r(D_DEVICE_SPARE_AREA_SIZE);
	g_dn_geom_saved[6] = dn_reg_r(D_CFG_DATA_BLOCK_SIZE);
	g_dn_geom_saved[7] = dn_reg_r(D_CFG_LAST_DATA_BLOCK_SIZE);
	g_dn_geom_saved[8] = dn_reg_r(D_CFG_NUM_DATA_BLOCKS);
	g_dn_geom_saved[9] = 0;

	/* Match vendor driver: enable interrupt sources + global enable (we poll). */
	dn_reg_w(D_INTR_STATUS(0), 0xffffffffU);
	dn_reg_w(0x420, 0xffffffffU);
	dn_reg_w(D_GLOBAL_INT_ENABLE, 1U);

	for (i = 0; i < 4; i++)
		id_out[i] = 0;
	bprintf("[NAND] Denali page=%u oob=%u ppb=%u row3=%u ecc=%u/%u step=%u bytes=%u features=%08x\n",
	        g_dn_page_size, g_dn_oob_size, g_dn_pages_per_blk, g_dn_row3,
	        g_dn_ecc_strength, g_dn_ecc_step, g_dn_ecc_step, g_dn_ecc_bytes, f);
	/* Best-effort chip ID via READID command on MAP11. */
	{
		uint8_t id[4];
		dn_irq_clear();
		dn_cmd(0x90);
		dn_addr(0x00);
		dn_read_data(id, 4);
		for (i = 0; i < 4; i++) id_out[i] = id[i];
	}
	if (!g_dn_indexed)
		bprintf("[NAND] warning: INDEX_ADDR not set; host access assumes indexed\n");
	return 0;
}

int nand_block_is_bad(uint32_t block)
{
	uint8_t oob[4];
	uint32_t page = block * g_dn_pages_per_blk;

	if (block >= NAND_TOTAL_BLOCKS)
		return 1;
	/* Raw OOB read: ECC off, spare transfer. */
	dn_reg_w(D_ECC_ENABLE, 0);
	dn_reg_w(D_TRANSFER_SPARE_REG, 1);
	if (dn_issue_read(page, g_dn_page_size) != 0)
		return 1;
	dn_read_data(oob, 4);
	return (oob[0] != 0xff || oob[1] != 0xff) ? 1 : 0;
}

static void (*s_nand_pump)(void);
static uint32_t s_nand_pump_cnt;

void nand_set_pump(void (*fn)(void))
{
	s_nand_pump = fn;
}

static void nand_pump_maybe(void)
{
	if (s_nand_pump && ((++s_nand_pump_cnt & 15U) == 0U))
		s_nand_pump();
}

int nand_read_page(uint32_t block, uint32_t page, uint8_t *buf)
{
	uint32_t total = g_dn_page_size + g_dn_oob_size;
	nand_pump_maybe();
	static uint8_t raw[2200];
	uint32_t steps = g_dn_page_size / g_dn_ecc_step;
	uint32_t i, pos, len, out = 0;
	uint32_t page_idx = block * g_dn_pages_per_blk + page;

	if (block >= NAND_TOTAL_BLOCKS || page >= g_dn_pages_per_blk)
		return -1;
	dn_reg_w(D_ECC_ENABLE, 0);
	dn_reg_w(D_TRANSFER_SPARE_REG, 0);
	if (dn_issue_read(page_idx, 0) != 0)
		return -1;
	dn_read_data(raw, total);
	/* Interleaved layout [ecc_step data][ecc_bytes ECC] per step; strip ECC. */
	for (i = 0; i < steps; i++) {
		pos = i * (g_dn_ecc_step + g_dn_ecc_bytes);
		len = g_dn_ecc_step;
		if (pos >= g_dn_page_size)
			pos += g_dn_oob_skip;
		else if (pos + len > g_dn_page_size)
			len = g_dn_page_size - pos;
		if (out + len > g_dn_page_size)
			len = g_dn_page_size - out;
		bw_memcpy(buf + out, raw + pos, len);
		out += len;
		if (len < g_dn_ecc_step && out < g_dn_page_size) {
			len = g_dn_ecc_step - len;
			if (out + len > g_dn_page_size)
				len = g_dn_page_size - out;
			bw_memcpy(buf + out, raw + g_dn_page_size + g_dn_oob_skip, len);
			out += len;
		}
	}
	return (out == g_dn_page_size) ? 0 : -1;
}

static void dn_restore_geometry(void)
{
	dn_reg_w(D_ECC_CORRECTION, g_dn_geom_saved[0]);
	dn_reg_w(D_PAGES_PER_BLOCK, g_dn_geom_saved[1]);
	dn_reg_w(D_DEVICE_WIDTH, g_dn_geom_saved[2]);
	dn_reg_w(D_TWO_ROW_ADDR_CYCLES, g_dn_geom_saved[3]);
	dn_reg_w(D_DEVICE_MAIN_AREA_SIZE, g_dn_geom_saved[4]);
	dn_reg_w(D_DEVICE_SPARE_AREA_SIZE, g_dn_geom_saved[5]);
	dn_reg_w(D_CFG_DATA_BLOCK_SIZE, g_dn_geom_saved[6]);
	dn_reg_w(D_CFG_LAST_DATA_BLOCK_SIZE, g_dn_geom_saved[7]);
	dn_reg_w(D_CFG_NUM_DATA_BLOCKS, g_dn_geom_saved[8]);
}

int g_nand_raw;   /* full-image restore: bypass per-partition whitelist */

void nand_restore_raw(int enable)
{
	g_nand_raw = enable ? 1 : 0;
}

static int is_writable_block(uint32_t block)
{
	if (g_nand_raw)
		return 1;
	/* SG350H red line: only boot loader slot (others free area), env block,
	 * kernel1, and the two UBI concat spans are writable. */
	if (block >= SG350H_ENV_REGION_PHYS / NAND_BLOCK_SIZE &&
	    block < (SG350H_ENV_REGION_PHYS + SG350H_ENV_REGION_SIZE) / NAND_BLOCK_SIZE)
		return 1;			/* env region 0x180000..0x200000 */
#ifdef SG350H_ENV_BOOT
	if (block >= SG350H_ENV_LOADER_PHYS / NAND_BLOCK_SIZE &&
	    block < (SG350H_ENV_LOADER_PHYS + SG350H_ENV_LOADER_MAX) / NAND_BLOCK_SIZE)
		return 1;			/* loader in others (mt7) free area */
#else
	if (block >= 0x00200000U / NAND_BLOCK_SIZE &&
	    block <  0x00400000U / NAND_BLOCK_SIZE)
		return 1;			/* loader slot (mt3 front 2M) */
#endif
	if (block >= 0x02200000U / NAND_BLOCK_SIZE &&
	    block <  0x04200000U / NAND_BLOCK_SIZE)
		return 1;			/* kernel1 */
	if (block >= SG350H_UBI0_START_BLK &&
	    block <  SG350H_UBI0_START_BLK + SG350H_UBI0_NR_BLKS)
		return 1;			/* ubiconcat0 */
	if (block >= SG350H_UBI1_START_BLK &&
	    block <  SG350H_UBI1_START_BLK + SG350H_UBI1_NR_BLKS)
		return 1;			/* ubiconcat1 */
	return 0;
}

int nand_erase_block(uint32_t block)
{
	uint32_t page = block * g_dn_pages_per_blk;
	uint32_t st;
	nand_pump_maybe();

	if (block >= NAND_TOTAL_BLOCKS || nand_block_is_bad(block))
		return -1;
	if (!is_writable_block(block)) {
		bprintf("[NAND] REFUSE erase on protected blk=%u!\n", block);
		return -1;
	}
	dn_irq_clear();
	dn_host_w(DENALI_MAP10 | page, DENALI_ERASE_CMD);
	st = dn_wait_irq(D_INTR__ERASE_COMP | D_INTR__ERASE_FAIL, 3000000U);
	return (st & D_INTR__ERASE_COMP) ? 0 : -1;
}

int nand_write_page(uint32_t block, uint32_t page, const uint8_t *buf)
{
	uint32_t page_idx = block * g_dn_pages_per_blk + page;
	static uint8_t dma_buf[NAND_PAGE_SIZE] __attribute__((aligned(64)));
	uint32_t addr, st, mode = DENALI_MAP10;
	nand_pump_maybe();

	if (block >= NAND_TOTAL_BLOCKS || page >= g_dn_pages_per_blk)
		return -1;
	if (!is_writable_block(block)) {
		bprintf("[NAND] REFUSE write on protected blk=%u pg=%u!\n", block, page);
		return -1;
	}
	bw_memcpy(dma_buf, buf, NAND_PAGE_SIZE);
	dcache_clean_range(dma_buf, NAND_PAGE_SIZE);
	addr = (uint32_t)(uintptr_t)dma_buf;
	dn_restore_geometry();
	dn_reg_w(D_ECC_ENABLE, 1);
	dn_reg_w(D_TRANSFER_SPARE_REG, 0);
	dn_reg_w(D_DMA_ENABLE, 1);
	(void)dn_reg_r(D_DMA_ENABLE);
	dn_irq_clear();
	/* Denali 32-bit DMA page program (same sequence as U-Boot's
	 * denali_setup_dma32 + denali_data_xfer; MAP01 PIO times out here). */
	dn_host_w(mode | page_idx, 0x2000U | (1U << 8) | 1U);
	dn_host_w(mode | ((addr >> 16) << 8), 0x2200U);
	dn_host_w(mode | ((addr & 0xffffU) << 8), 0x2300U);
	dn_host_w(mode | 0x14000U, 0x2400U);
	st = dn_wait_irq(D_INTR__DMA_CMD_COMP | D_INTR__INT_ACT |
	                 D_INTR__PROGRAM_FAIL, 3000000U);
	dn_reg_w(D_DMA_ENABLE, 0);
	dn_reg_w(D_ECC_ENABLE, 0);
	dn_reg_w(D_TRANSFER_SPARE_REG, 0);
	if (!(st & (D_INTR__DMA_CMD_COMP | D_INTR__INT_ACT)))
		return -1;
	if (st & D_INTR__PROGRAM_FAIL)
		return -1;
	return 0;
}


static uint32_t sg_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int sg_env_read(uint8_t *buf)
{
	uint32_t blk0 = SG350H_ENV_REGION_PHYS / NAND_BLOCK_SIZE;
	uint32_t nblk = SG350H_ENV_REGION_SIZE / NAND_BLOCK_SIZE;
	uint32_t i;

	for (i = 0; i < nblk; i++) {
		uint32_t pg;
		for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
			uint32_t off = (i * NAND_PAGES_PER_BLK + pg) * NAND_PAGE_SIZE;
			if (nand_read_page(blk0 + i, pg, buf + off) != 0)
				return -1;
		}
	}
	if (sg_le32(buf) != crc32_ieee(buf + 4, SG350H_ENV_REGION_SIZE - 4))
		return -1;
	return 0;
}

/* Read bootcmd from the vendor env (read-only). Returns 0 if found. */
int sg350h_env_get_bootcmd(char *out, uint32_t outlen)
{
	static uint8_t env[SG350H_ENV_REGION_SIZE];
	uint32_t p = 4, n = SG350H_ENV_REGION_SIZE;

	if (sg_env_read(env) != 0)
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

static void sg_put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/* Rewrite bootcmd in the SG350H plain U-Boot env (mtd1+0x180000, 512 KiB,
 * 4-byte LE CRC32 over the remaining 524284 bytes) and write it back.
 * Returns 0 on success, negative on error. */
int sg350h_env_set_bootcmd(const char *cmd, char *err, uint32_t errlen)
{
	static uint8_t in[SG350H_ENV_REGION_SIZE];
	static uint8_t out[SG350H_ENV_REGION_SIZE];
	uint32_t p, outpos, n = SG350H_ENV_REGION_SIZE, i;
	uint32_t blk0 = SG350H_ENV_REGION_PHYS / NAND_BLOCK_SIZE;
	uint32_t nblk = SG350H_ENV_REGION_SIZE / NAND_BLOCK_SIZE;
	int found = 0;

	for (i = 0; i < nblk; i++) {
		uint32_t pg;
		for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
			uint32_t off = (i * NAND_PAGES_PER_BLK + pg) * NAND_PAGE_SIZE;
			if (nand_read_page(blk0 + i, pg, in + off) != 0) {
				bsnprintf(err, errlen, "读 env 失败 blk=%u", blk0 + i);
				return -1;
			}
		}
	}
	if (sg_le32(in) != crc32_ieee(in + 4, SG350H_ENV_REGION_SIZE - 4)) {
		bsnprintf(err, errlen, "env CRC 校验失败");
		return -1;
	}
	bw_memset(out, 0, sizeof(out));
	bw_memset(out + 4, 0, SG350H_ENV_REGION_SIZE - 4);
	outpos = 4;
	p = 4;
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
			bw_memcpy(out + outpos, in + s, l);
			outpos += l;
		}
		p = e + 1;
	}
	if (!found) {
		uint32_t cl = (uint32_t)bw_strlen(cmd);
		bw_memcpy(out + outpos, "bootcmd=", 8); outpos += 8;
		bw_memcpy(out + outpos, cmd, cl); outpos += cl;
		out[outpos++] = 0;
	}
	out[outpos] = 0;
	out[outpos + 1 < SG350H_ENV_REGION_SIZE ? outpos + 1 : outpos] = 0;
	sg_put_le32(out, crc32_ieee(out + 4, SG350H_ENV_REGION_SIZE - 4));

	for (i = 0; i < nblk; i++) {
		if (nand_erase_block(blk0 + i) != 0) {
			bsnprintf(err, errlen, "擦除 env 块 %u 失败", blk0 + i);
			return -1;
		}
	}
	for (i = 0; i < nblk; i++) {
		uint32_t pg;
		for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
			uint32_t off = (i * NAND_PAGES_PER_BLK + pg) * NAND_PAGE_SIZE;
			if (nand_write_page(blk0 + i, pg, out + off) != 0) {
				bsnprintf(err, errlen, "写 env 失败 blk=%u", blk0 + i);
				return -1;
			}
		}
	}
	for (i = 0; i < nblk; i++) {
		uint32_t pg;
		for (pg = 0; pg < NAND_PAGES_PER_BLK; pg++) {
			uint32_t off = (i * NAND_PAGES_PER_BLK + pg) * NAND_PAGE_SIZE;
			if (nand_read_page(blk0 + i, pg, in + off) != 0 ||
			    bw_memcmp(in + off, out + off, NAND_PAGE_SIZE) != 0) {
				bsnprintf(err, errlen, "env 读回校验失败 blk=%u", blk0 + i);
				return -1;
			}
		}
	}
	return 0;
}

/* SG350H factory/ZWRT physical partition table (256 MiB, 128 KiB blocks) */
static const struct mtd_info_entry g_mtd_table_sg350h[] = {
	{ "boot",           0x0000000U, 0x0200000U },
#ifdef SG350H_ENV_BOOT
	{ "loader",         0x4300000U, 0x0100000U },
#else
	{ "loader",         0x0200000U, 0x0200000U },
#endif
	{ "ubiconcat0",     0x0400000U, 0x1e00000U },
	{ "kernel1",        0x2200000U, 0x2000000U },
	{ "others",         0x4200000U, 0x0600000U },
	{ "parameter tags", 0x4800000U, 0x0400000U },
	{ "ubiconcat1",     0x4c00000U, 0x0b300000U },
	{ "GN25L95_datas",  0xff00000U, 0x0100000U },
};

const struct mtd_info_entry *get_mtd_table(uint32_t *count)
{
	if (count)
		*count = sizeof(g_mtd_table_sg350h) / sizeof(g_mtd_table_sg350h[0]);
	return g_mtd_table_sg350h;
}

int hw_is_f7610m0(void) { return 0; }
int hw_is_hx5_fm1pro(void) { return 0; }
int hw_is_g7611v2(void) { return 0; }
int hw_is_g7715v5(void) { return 0; }
int hw_is_g7615_ct(void) { return 0; }
const char *hw_get_model_name(void) { return "SG350H"; }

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

