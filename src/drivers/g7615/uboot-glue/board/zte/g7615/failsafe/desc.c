// SPDX-License-Identifier: GPL-2.0+
#include <config.h>
#include <linux/kernel.h>
#include "desc.h"

/*
 * G7615 front-panel lamps (9 on the board): power, pon, los, four LAN
 * lamps and two USB lamps. GPIO = bank * 16 + offset.
 *
 * Three of them (power/pon/usb1) were confirmed working with the GPIO pin
 * numbers below. The four LAN lamps and usb2 were missing from the old ZWRT
 * DTS; their real pins come from the OEM DTS dump (fdt_133.dump.txt, node
 * "leds", compatible "zxic,zx-leds"): lan0-3 are gpio4.2..5 (pin 66-69),
 * usb2 is gpio2.6 (pin 38). bank4 base 0x10d10100 matches the OEM DT exactly.
 * All active low (OEM gpios flag = GPIO_ACTIVE_LOW).
 *
 * power is first so the tick's end-of-window restore (lamp_bits[0]) keeps
 * the power lamp steadily on, as it is before recovery is entered.
 */
static const struct rtk_led g7615_lamps[] = {
	{ .pin = 13, .active_low = true },	/* power gpio0.13 (ZWRT; default on) */
	{ .pin = 9,  .active_low = true },	/* power gpio0.9  (OEM;  default on) */
	{ .pin = 63, .active_low = true },	/* pon   gpio3.15 */
	{ .pin = 34, .active_low = true },	/* los   gpio2.2  */
	{ .pin = 66, .active_low = true },	/* lan0  gpio4.2 */
	{ .pin = 67, .active_low = true },	/* lan1  gpio4.3 */
	{ .pin = 68, .active_low = true },	/* lan2  gpio4.4 */
	{ .pin = 69, .active_low = true },	/* lan3  gpio4.5 */
	{ .pin = 35, .active_low = true },	/* usb1  gpio2.3  */
	{ .pin = 38, .active_low = true },	/* usb2  gpio2.6  */
};

static const struct rtk_board_variant g7615_variant = {
	.lamp = g7615_lamps,
	.nr_lamps = ARRAY_SIZE(g7615_lamps),
	.pwr = { .pin = 13, .active_low = true },	/* power, boot beat / restore */
	.ports = "3xGE (LAN2/3/4)",
};

static const struct rtk_board_desc g7615_desc = {
	.name = "STAR G7615",
	.version = "2026.12",
	.variant = &g7615_variant,
	.reset_pin = 26,	/* gpio1.10 (16+10), active low; G7615 reset key */
	.reset_active_low = true,
};

const struct rtk_board_desc *rtk_board_desc(void)
{
	return &g7615_desc;
}
