// SPDX-License-Identifier: GPL-2.0-only
/*
 * Status lamps and the reset key, shared by the boards on this platform.
 *
 * A board lists its lamps once, in the order they sit on the front panel. What
 * they show is the same everywhere and runs along that order: a runner while
 * the recovery page waits, a progress bar while Flash is written, and a result
 * that stays until the next operation. Only the number of lamps differs.
 *
 * The power lamp sits outside that array: while u-boot runs it beats once a
 * second from the cyclic tick, and the preboot hook hands it back before the
 * OS runs. Everywhere else it stays with its previous owner.
 */
#include <config.h>
#include <cyclic.h>
#include <time.h>
#include <string.h>
#include "desc.h"
#include "zx_platform.h"
#include "led.h"
#include <asm/io.h>
#include <linux/delay.h>
#include <linux/kernel.h>

#define BOOT_SWEEP_MS	600

/*
 * SG350H lamps span four GPIO banks, so they cannot be driven as one
 * same-bank group like the Realtek boards. lamp_bits[i] is BIT(i), the pattern
 * bit for panel lamp i; lamp_pins[i] is its global GPIO number.
 */
static unsigned int lamp_pins[RTL9617C_GPIO_BANK_PINS];
static u32 lamp_bits[RTL9617C_GPIO_BANK_PINS];
static unsigned int lamp_nr;
static u32 lamp_inverted;
static enum rtk_led_state lamp_state;
static ulong lamp_since;
static size_t lamp_done, lamp_total;
static u32 lamp_lit;

#define LAMP_ALL (lamp_nr ? (BIT(lamp_nr) - 1) : 0)

static unsigned int pwr_pin;
static bool pwr_inverted;
static bool pwr_claimed, pwr_on;
static ulong pwr_since;
static struct cyclic_info pwr_cyclic;
static bool pwr_cyclic_on;

static int lamp_select(void)
{
	const struct rtk_board_variant *variant = rtk_board_desc()->variant;
	unsigned int i;

	if (!variant || !variant->nr_lamps ||
	    variant->nr_lamps > RTL9617C_GPIO_BANK_PINS)
		return -1;
	lamp_nr = variant->nr_lamps;
	lamp_inverted = 0;
	for (i = 0; i < lamp_nr; i++) {
		lamp_pins[i] = variant->lamp[i].pin;
		if (lamp_pins[i] >= RTL9617C_GPIO_PINS)
			return -1;
		lamp_bits[i] = BIT(i);
		if (variant->lamp[i].active_low)
			lamp_inverted |= lamp_bits[i];
	}
	lamp_lit = 0;

	return 0;
}

static void lamp_release(void)
{
	/* Per-pin lamps have no group to hand back; leave them as-is. */
}

/* Polled on every NAND page, so touch GPIO only when the pattern changes. */
static void lamp_show(u32 lit)
{
	unsigned int i;

	if (lit == lamp_lit)
		return;
	lamp_lit = lit;
	for (i = 0; i < lamp_nr; i++) {
		bool on = !!(lit & lamp_bits[i]);
		bool inv = !!(lamp_inverted & lamp_bits[i]);
		rtl9617c_gpio_output(lamp_pins[i], inv ? !on : on);
	}
}

/*
 * The power lamp: claimed by rtk_board_boot_beat() for the normal boot path,
 * released again by RTK_LEDS_OFF or by the first panel claim. The cyclic
 * tick below keeps it blinking without a dedicated poll site.
 */
static void pwr_release(void)
{
	pwr_claimed = false;
}

static void pwr_tick(void)
{
	bool on;

	if (!pwr_claimed)
		return;
	on = get_timer(pwr_since) % 1000 < 500;
	if (on == pwr_on)
		return;
	pwr_on = on;
	rtl9617c_gpio_output(pwr_pin, pwr_inverted ? !on : on);
}

static void pwr_cyclic_run(struct cyclic_info *cyclic)
{
	pwr_tick();
}

static int pwr_claim(void)
{
	const struct rtk_board_variant *variant = rtk_board_desc()->variant;

	if (pwr_claimed)
		return 0;
	if (!variant || variant->pwr.pin >= RTL9617C_GPIO_PINS)
		return -1;
	pwr_pin = variant->pwr.pin;
	pwr_inverted = variant->pwr.active_low;
	rtl9617c_led_release();
	rtl9617c_gpio_output(pwr_pin, pwr_inverted ? 1 : 0);	/* off */
	pwr_claimed = true;
	pwr_on = false;
	pwr_since = get_timer(0);
	if (!pwr_cyclic_on) {
		cyclic_register(&pwr_cyclic, pwr_cyclic_run, 50 * 1000, "rtk_pwr");
		pwr_cyclic_on = true;
	}

	return 0;
}

/* The normal boot path: the power lamp beats once a second while u-boot
 * runs, until the preboot hook hands the lamps back. */
void rtk_board_boot_beat(void)
{
	if (pwr_claim())
		return;
	pwr_since = get_timer(0);
}

void rtk_board_boot_leds(void)
{
	unsigned int i;

	if (lamp_state != RTK_LEDS_OFF || lamp_select())
		return;
	for (i = 0; i < lamp_nr; i++) {
		lamp_show(lamp_bits[i]);
		mdelay(BOOT_SWEEP_MS / lamp_nr);
	}
	lamp_show(0);
	lamp_release();
	rtk_board_leds(RTK_LEDS_IDLE);
}

static u32 lamp_heartbeat(ulong t)
{
	t %= 2000;

	return t < 100 || (t >= 250 && t < 350) ? LAMP_ALL : 0;
}

/* One lamp runs along the panel, the one it just left still glowing. */
static u32 lamp_runner(ulong t)
{
	unsigned int step = t / 150 % lamp_nr;

	return step ? lamp_bits[step] | lamp_bits[step - 1] : lamp_bits[0];
}

/* The lamps before the current step stay on, the current one blinks. */
static u32 lamp_bar(ulong t)
{
	unsigned int step = lamp_total ?
		min_t(size_t, lamp_done * lamp_nr / lamp_total, lamp_nr - 1) : 0;
	u32 lit = 0;
	unsigned int i;

	for (i = 0; i < step; i++)
		lit |= lamp_bits[i];
	if (t / 300 % 2 == 0)
		lit |= lamp_bits[step];

	return lit;
}

/* Every other lamp, swapping places. */
static u32 lamp_alternate(ulong t)
{
	unsigned int i, phase = t / 150 % 2;
	u32 lit = 0;

	for (i = phase; i < lamp_nr; i += 2)
		lit |= lamp_bits[i];

	return lit;
}

/* Also called from NAND page loops, so a stalled write freezes the pattern. */
void rtk_board_leds_poll(void)
{
	ulong t;
	u32 lit = 0;

	if (lamp_state == RTK_LEDS_OFF)
		return;
	t = get_timer(lamp_since);
	switch (lamp_state) {
	case RTK_LEDS_HELD:
		lit = LAMP_ALL;
		break;
	case RTK_LEDS_WEB:
		if (t < 5000)
			lit = (t / 200 % 2 == 0) ? LAMP_ALL : 0;
		else {
			lamp_state = RTK_LEDS_IDLE;
			lamp_since = get_timer(0);
			lit = lamp_runner(0);
		}
		break;
	case RTK_LEDS_IDLE:
		lit = lamp_runner(t);
		break;
	case RTK_LEDS_UPLOAD:
		if (t / 50 % 2 == 0)
			lit = lamp_bits[0];
		break;
	case RTK_LEDS_BUSY:
		lit = lamp_bar(t);
		break;
	case RTK_LEDS_DONE:
		lit = t < 2000 ? LAMP_ALL : lamp_heartbeat(t - 2000);
		break;
	case RTK_LEDS_FAILED:
		lit = lamp_alternate(t);
		break;
	default:
		break;
	}
	lamp_show(lit);
}

void rtk_board_leds(enum rtk_led_state state)
{
	if (state == RTK_LEDS_OFF) {
		pwr_release();
		if (lamp_state != RTK_LEDS_OFF)
			lamp_release();
		lamp_state = RTK_LEDS_OFF;
		return;
	}
	if (lamp_state == RTK_LEDS_OFF) {
		if (lamp_select())
			return;
		pwr_release();
	} else if (state == lamp_state) {
		return;
	} else if (state == RTK_LEDS_IDLE &&
		   (lamp_state == RTK_LEDS_DONE ||
		    lamp_state == RTK_LEDS_FAILED)) {
		/* Results stay until the next upload or write replaces them. */
		return;
	}
	lamp_state = state;
	lamp_since = get_timer(0);
	rtk_board_leds_poll();
}

void rtk_board_leds_busy(size_t done, size_t total)
{
	if (lamp_state != RTK_LEDS_BUSY)
		lamp_done = lamp_total = 0;
	if (total) {
		lamp_done = min(done, total);
		lamp_total = total;
	}
	rtk_board_leds(RTK_LEDS_BUSY);
}

void rtk_board_leds_progress(size_t bytes)
{
	if (lamp_state == RTK_LEDS_BUSY)
		lamp_done += bytes;
}

/* Status lamps for long NAND operations (see include/cortina_nand.h). */
void cortina_nand_poll(void)
{
	rtk_board_leds_poll();
}

void cortina_nand_progress(size_t bytes)
{
	rtk_board_leds_progress(bytes);
}

/*
 * Recovery-entry all-lamp flash. It must keep blinking for a full 5 seconds
 * while HTTP starts up. HTTP startup blocks in the PHY-link wait loop with no
 * httpd poll running, so the flash is driven from two independent poll sites:
 * the GE driver's link-wait loop (zx_recovery_led_tick) and httpd's own poll.
 * Both call the same time-based tick, so whichever runs keeps the pattern going.
 */
static bool web_flash_active;
static ulong web_flash_since;
static u32 web_flash_pmx[RTL9617C_GPIO_BANK_PINS];
static u8  web_flash_pmx_off[RTL9617C_GPIO_BANK_PINS];

/*
 * Give the non-power lamps back after the 5s window: restore each pad's
 * original pinmux, then clear its direction bit only (do NOT touch the mux
 * again) so the LED/PHY function drives it as before. Power lamps stay
 * driven on (active low -> level 0), as they are before recovery is entered.
 */
static void web_flash_release(void)
{
	unsigned int i;

	for (i = 2; i < lamp_nr; i++) {
		zx_pinmux_restore(web_flash_pmx_off[i], web_flash_pmx[i]);
		zx_gpio_release_input(lamp_pins[i]);
	}
	if (lamp_nr > 0)
		rtl9617c_gpio_output(lamp_pins[0], 0);
	if (lamp_nr > 1)
		rtl9617c_gpio_output(lamp_pins[1], 0);
	lamp_lit = ~0;
	lamp_state = RTK_LEDS_OFF;
}

void zx_recovery_led_tick(void)
{
	ulong t;

	if (!web_flash_active)
		return;
	t = get_timer(web_flash_since);
	if (t >= 5000) {		/* window over: hand non-power lamps back */
		web_flash_release();
		web_flash_active = false;
		return;
	}
	lamp_state = RTK_LEDS_HELD;	/* keep other poll sites off the lamps */
	lamp_show((t / 200 % 2 == 0) ? LAMP_ALL : 0);
}

void rtk_board_leds_web_flash(void)
{
	unsigned int i;

	if (rtk_board_desc()->variant == NULL || lamp_select())
		return;

	web_flash_since = get_timer(0);
	web_flash_active = true;

	/* Save the pads' original pinmux now, before the first lamp_show()
	 * switches them to GPIO, so release can give them back. Power lamps
	 * (index 0,1) stay driven, so only save from 2 on. */
	for (i = 2; i < lamp_nr; i++)
		web_flash_pmx[i] = zx_pinmux_save(lamp_pins[i],
						  &web_flash_pmx_off[i]);

	lamp_lit = ~0;			/* force the first tick's lamp_show() through */
	zx_recovery_led_tick();		/* light immediately */
}
