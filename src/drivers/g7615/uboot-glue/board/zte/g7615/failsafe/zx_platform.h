/* SPDX-License-Identifier: GPL-2.0+ */
/* ZX279132 platform declarations for the shared web failsafe code. */
#ifndef __ZX_PLATFORM_H
#define __ZX_PLATFORM_H

#include <linux/types.h>

#define RTL9617C_GPIO_BANKS	5
#define RTL9617C_GPIO_BANK_PINS	16
#define RTL9617C_GPIO_PINS	(RTL9617C_GPIO_BANKS * RTL9617C_GPIO_BANK_PINS)

struct rtl9617c_gpio_group {
	unsigned int bank;
	u32 mask;
	u32 mux;
	u32 cfg;
	u32 out;
};

int rtl9617c_gpio_group_select(struct rtl9617c_gpio_group *group,
			       const unsigned int *pins, unsigned int count);
void rtl9617c_gpio_group_claim(struct rtl9617c_gpio_group *group, u32 values);
void rtl9617c_gpio_group_write(struct rtl9617c_gpio_group *group, u32 values);
void rtl9617c_gpio_group_release(struct rtl9617c_gpio_group *group);
void rtl9617c_led_release(void);
void rtl9617c_gpio_input(unsigned int pin);
void rtl9617c_gpio_output(unsigned int pin, bool value);
void rtl9617c_gpio_set(unsigned int pin, bool value);
void zx_gpio_release_input(unsigned int pin);
bool rtl9617c_gpio_get(unsigned int pin);
u32 zx_pinmux_save(unsigned int gpio, u8 *offset);
void zx_pinmux_restore(u8 offset, u32 word);
bool rtl9617c_memory_is_reserved(ulong start, size_t size);

#endif
