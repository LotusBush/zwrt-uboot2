// SPDX-License-Identifier: GPL-2.0+
/*
 * ZX279133 platform shim for the web failsafe panel.
 * Provides the small platform API the shared failsafe code expects
 * (GPIO access, reserved-memory check) on the ZX279133 register map
 * taken from the ZWRT kernel driver (patches-7.3/120-gpio-zx279133).
 */
#include <config.h>
#include <asm/io.h>
#include <asm/global_data.h>
#include <linux/kernel.h>
#include <linux/errno.h>
#include <linux/sizes.h>
#include <lmb.h>
#include <alist.h>
#include "desc.h"
#include "failsafe.h"
#include "zx_platform.h"

DECLARE_GLOBAL_DATA_PTR;

#define ZX_GPIO_BASE		0x10d10000UL
#define ZX_GPIO_BANK_STRIDE	0x40
#define ZX_GPIO_BANKS		5

#define ZX_GPIO_DIR		0x00
#define ZX_GPIO_DATA		0x14
#define ZX_GPIO_SET		0x18
#define ZX_GPIO_CLEAR		0x1c


static inline void __iomem *zx_gpio_bank(unsigned int pin)
{
	unsigned int bank = pin / RTL9617C_GPIO_BANK_PINS;

	if (pin >= RTL9617C_GPIO_PINS)
		return NULL;
	return (void __iomem *)(ZX_GPIO_BASE + bank * ZX_GPIO_BANK_STRIDE);
}

static inline u32 zx_gpio_bit(unsigned int pin)
{
	return BIT(pin % RTL9617C_GPIO_BANK_PINS);
}

/*
 * Pin multiplexing.  The ZWRT kernel pinctrl driver (patches-7.3/
 * 110-pinctrl-zx279133.patch) switches a pad to its GPIO function when the
 * line is requested; without that the GPIO data bit reads 0 and the reset
 * key looks permanently pressed.  Tables and the per-bank packing below are
 * copied 1:1 from that driver, and the gpio -> pin mapping from the
 * gpio-ranges of zx279133.dtsi.
 */
#define ZX_PINCTRL_BASE		0x10e20000UL
#define ZX_PINCTRL_BANKS	6
#define ZX_NUM_PINS		70

struct zx_mux_range {
	u8 count;
	u8 width;
};

struct zx_gpio_mux_range {
	u8 start;
	u8 count;
	u8 value;
};

static const struct zx_mux_range zx_mux_ranges[ZX_PINCTRL_BANKS][6] = {
	{ { 5, 3 }, { 1, 2 }, { 2, 1 }, { 2, 2 }, { 2, 1 }, { 3, 2 } },
	{ { 2, 3 }, { 3, 2 }, { 3, 3 }, { 2, 2 } },
	{ { 2, 2 }, { 7, 1 }, { 2, 2 }, { 1, 3 }, { 6, 1 } },
	{ { 6, 3 }, { 7, 2 } },
	{ { 2, 2 }, { 8, 1 } },
	{ { 4, 2 } },
};

static const u8 zx_mux_range_counts[ZX_PINCTRL_BANKS] = { 6, 4, 5, 2, 2, 1 };
static const u8 zx_bank_pins[ZX_PINCTRL_BANKS] = { 15, 10, 18, 13, 10, 4 };

static const struct zx_gpio_mux_range zx_gpio_mux_ranges[] = {
	{ 0, 5, 3 }, { 5, 3, 1 }, { 8, 2, 3 }, { 10, 2, 1 },
	{ 12, 2, 3 }, { 14, 1, 1 }, { 15, 2, 3 }, { 17, 2, 1 },
	{ 19, 4, 3 }, { 23, 1, 1 }, { 24, 1, 2 }, { 25, 2, 3 },
	{ 27, 7, 1 }, { 34, 2, 2 }, { 36, 1, 3 }, { 37, 6, 1 },
	{ 43, 6, 3 }, { 49, 2, 2 }, { 51, 1, 1 }, { 52, 4, 2 },
	{ 56, 2, 2 }, { 58, 8, 1 }, { 66, 1, 3 }, { 67, 1, 2 },
	{ 68, 2, 3 },
};

/* gpio-ranges of zx279133.dtsi: { first gpio, first pin, count } */
static const struct {
	u8 gpio;
	u8 pin;
	u8 count;
} zx_gpio_ranges[] = {
	{ 0, 14, 1 }, { 1, 0, 14 }, { 15, 15, 1 },
	{ 16, 16, 9 }, { 25, 66, 4 }, { 29, 25, 3 },
	{ 32, 28, 16 }, { 48, 44, 16 }, { 64, 60, 6 },
};

static int zx_gpio_to_pinctrl_pin(unsigned int gpio)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx_gpio_ranges); i++) {
		const typeof(zx_gpio_ranges[0]) *r = &zx_gpio_ranges[i];

		if (gpio >= r->gpio && gpio < r->gpio + r->count)
			return r->pin + gpio - r->gpio;
	}

	return -1;
}

static int zx_pinctrl_pin_data(unsigned int pin, u8 *offset, u8 *shift,
			       u8 *width)
{
	unsigned int bank, index = 0;

	for (bank = 0; bank < ZX_PINCTRL_BANKS; bank++) {
		unsigned int r, entry, sh = 0;

		for (r = 0; r < zx_mux_range_counts[bank]; r++) {
			const struct zx_mux_range *range = &zx_mux_ranges[bank][r];

			for (entry = 0; entry < range->count; entry++, index++) {
				if (index == pin) {
					*offset = bank * sizeof(u32);
					*shift = sh + entry * range->width;
					*width = range->width;
					return 0;
				}
			}
			sh += range->count * range->width;
		}
	}

	return -EINVAL;
}

static u8 zx_gpio_mux_value(unsigned int pin)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx_gpio_mux_ranges); i++) {
		const struct zx_gpio_mux_range *r = &zx_gpio_mux_ranges[i];

		if (pin >= r->start && pin < r->start + r->count)
			return r->value;
	}

	return 0;
}

/* Switch a GPIO line's pad to its GPIO function (idempotent). */
static void zx_gpio_pinctrl(unsigned int gpio)
{
	void __iomem *base;
	u8 offset, shift, width;
	u32 mask, value;
	int pin;

	pin = zx_gpio_to_pinctrl_pin(gpio);
	if (pin < 0 || pin >= ZX_NUM_PINS)
		return;
	if (zx_pinctrl_pin_data(pin, &offset, &shift, &width) || !width)
		return;
	mask = ((1u << width) - 1) << shift;
	value = (u32)zx_gpio_mux_value(pin) << shift;
	base = (void __iomem *)(ZX_PINCTRL_BASE + offset);
	writel((readl(base) & ~mask) | value, base);
}

void rtl9617c_led_release(void) { }

int rtl9617c_gpio_group_select(struct rtl9617c_gpio_group *group,
			       const unsigned int *pins, unsigned int count)
{
	unsigned int i;

	if (!count || count > RTL9617C_GPIO_BANK_PINS || pins[0] >= RTL9617C_GPIO_PINS)
		return -EINVAL;
	group->bank = pins[0] / RTL9617C_GPIO_BANK_PINS;
	group->mask = 0;
	for (i = 0; i < count; i++) {
		if (pins[i] >= RTL9617C_GPIO_PINS ||
		    pins[i] / RTL9617C_GPIO_BANK_PINS != group->bank)
			return -EINVAL;
		group->mask |= zx_gpio_bit(pins[i]);
	}
	return 0;
}

void rtl9617c_gpio_group_claim(struct rtl9617c_gpio_group *group, u32 values)
{
	void __iomem *b = (void __iomem *)(ZX_GPIO_BASE +
					   group->bank * ZX_GPIO_BANK_STRIDE);
	unsigned int i;

	for (i = 0; i < RTL9617C_GPIO_BANK_PINS; i++) {
		if (group->mask & BIT(i))
			zx_gpio_pinctrl(group->bank * RTL9617C_GPIO_BANK_PINS + i);
	}

	group->out = readw(b + ZX_GPIO_DATA);
	writew(values & group->mask, b + ZX_GPIO_SET);
	writew((~values) & group->mask, b + ZX_GPIO_CLEAR);
	writew(readw(b + ZX_GPIO_DIR) | group->mask, b + ZX_GPIO_DIR);
}

void rtl9617c_gpio_group_write(struct rtl9617c_gpio_group *group, u32 values)
{
	void __iomem *b = (void __iomem *)(ZX_GPIO_BASE +
					   group->bank * ZX_GPIO_BANK_STRIDE);

	writew(values & group->mask, b + ZX_GPIO_SET);
	writew((~values) & group->mask, b + ZX_GPIO_CLEAR);
}

void rtl9617c_gpio_group_release(struct rtl9617c_gpio_group *group)
{
	(void)group;
}

/*
 * Save/restore a pad's pinmux word so failsafe LED blinking can hand the line
 * back to its original owner (PHY/LED function) when the window is over.
 * Returns the register offset and the saved word; restore writes it verbatim.
 */
u32 zx_pinmux_save(unsigned int gpio, u8 *offset)
{
	void __iomem *base;
	u8 shift, width;
	int pin = zx_gpio_to_pinctrl_pin(gpio);

	*offset = 0xff;
	if (pin < 0 || pin >= ZX_NUM_PINS)
		return 0;
	if (zx_pinctrl_pin_data(pin, offset, &shift, &width))
		return 0;
	base = (void __iomem *)(ZX_PINCTRL_BASE + *offset);
	return readl(base);
}

void zx_pinmux_restore(u8 offset, u32 word)
{
	void __iomem *base;

	if (offset == 0xff)
		return;
	base = (void __iomem *)(ZX_PINCTRL_BASE + offset);
	writel(word, base);
}

void rtl9617c_gpio_input(unsigned int pin)
{
	void __iomem *b = zx_gpio_bank(pin);

	if (!b)
		return;
	zx_gpio_pinctrl(pin);
	writew(readw(b + ZX_GPIO_DIR) & ~zx_gpio_bit(pin), b + ZX_GPIO_DIR);
}

/*
 * Release a pad to input without touching its pinmux. Used after restoring the
 * original pinmux, so the pad is neither driven nor re-muxed back to GPIO.
 */
void zx_gpio_release_input(unsigned int pin)
{
	void __iomem *b = zx_gpio_bank(pin);

	if (!b)
		return;
	writew(readw(b + ZX_GPIO_DIR) & ~zx_gpio_bit(pin), b + ZX_GPIO_DIR);
}

void rtl9617c_gpio_output(unsigned int pin, bool value)
{
	void __iomem *b = zx_gpio_bank(pin);

	if (!b)
		return;
	zx_gpio_pinctrl(pin);
	if (value)
		writew(zx_gpio_bit(pin), b + ZX_GPIO_SET);
	else
		writew(zx_gpio_bit(pin), b + ZX_GPIO_CLEAR);
	writew(readw(b + ZX_GPIO_DIR) | zx_gpio_bit(pin), b + ZX_GPIO_DIR);
}

void rtl9617c_gpio_set(unsigned int pin, bool value)
{
	void __iomem *b = zx_gpio_bank(pin);

	if (!b)
		return;
	writew(zx_gpio_bit(pin), b + (value ? ZX_GPIO_SET : ZX_GPIO_CLEAR));
}

bool rtl9617c_gpio_get(unsigned int pin)
{
	void __iomem *b = zx_gpio_bank(pin);

	if (!b)
		return false;
	return !!(readw(b + ZX_GPIO_DATA) & zx_gpio_bit(pin));
}

/* Reject RAM ranges that carry the no-map DMA reservations (SEDDR/BMU/HASH/IDM). */
bool rtl9617c_memory_is_reserved(ulong start, size_t size)
{
	const struct alist *used = &lmb_get()->used_mem;
	const struct lmb_region *region;

	if (!size || start + size < start)
		return true;
	alist_for_each(region, used) {
		phys_size_t off;

		if (!(region->flags & LMB_NOMAP) || start < region->base)
			continue;
		off = start - region->base;
		if (off < region->size && size <= region->size - off)
			return true;
	}
	return false;
}
