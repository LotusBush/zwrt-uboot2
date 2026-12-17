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

void rtl9617c_gpio_input(unsigned int pin)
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
