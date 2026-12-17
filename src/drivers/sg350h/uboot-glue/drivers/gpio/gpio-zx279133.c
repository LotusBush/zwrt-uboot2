// SPDX-License-Identifier: GPL-2.0+
/*
 * ZTE ZX279133 GPIO controller (U-Boot DM driver).
 *
 * Register layout copied from the ZWRT kernel driver
 * drivers/gpio/gpio-zx279133.c: five banks of 16-bit registers
 * (bank 4 exposes 6 lines), 0x40 bytes per bank.
 */
#include <dm.h>
#include <linux/bitops.h>
#include <linux/errno.h>
#include <asm/gpio.h>
#include <asm/io.h>

#define ZX_GPIO_DIR		0x00
#define ZX_GPIO_DATA		0x14
#define ZX_GPIO_SET		0x18
#define ZX_GPIO_CLEAR		0x1c

struct zx279133_gpio_priv {
	void __iomem *base;
};

static int zx279133_gpio_get_value(struct udevice *dev, unsigned offset)
{
	struct zx279133_gpio_priv *priv = dev_get_priv(dev);

	return !!(readw(priv->base + ZX_GPIO_DATA) & BIT(offset));
}

static int zx279133_gpio_set_value(struct udevice *dev, unsigned offset,
				   int value)
{
	struct zx279133_gpio_priv *priv = dev_get_priv(dev);

	writew(BIT(offset), priv->base + (value ? ZX_GPIO_SET : ZX_GPIO_CLEAR));
	return 0;
}

static int zx279133_gpio_get_function(struct udevice *dev, unsigned offset)
{
	struct zx279133_gpio_priv *priv = dev_get_priv(dev);

	if (readw(priv->base + ZX_GPIO_DIR) & BIT(offset))
		return GPIOF_OUTPUT;
	return GPIOF_INPUT;
}

static int zx279133_gpio_direction_input(struct udevice *dev, unsigned offset)
{
	struct zx279133_gpio_priv *priv = dev_get_priv(dev);
	u16 dir = readw(priv->base + ZX_GPIO_DIR);

	writew(dir & ~BIT(offset), priv->base + ZX_GPIO_DIR);
	return 0;
}

static int zx279133_gpio_direction_output(struct udevice *dev,
					  unsigned offset, int value)
{
	struct zx279133_gpio_priv *priv = dev_get_priv(dev);
	u16 dir;

	/* Latch the level before enabling the output driver. */
	zx279133_gpio_set_value(dev, offset, value);
	dir = readw(priv->base + ZX_GPIO_DIR);
	writew(dir | BIT(offset), priv->base + ZX_GPIO_DIR);
	return 0;
}

static int zx279133_gpio_set_flags(struct udevice *dev, unsigned int offset,
				   ulong flags)
{
	if (flags & GPIOD_IS_OUT)
		return zx279133_gpio_direction_output(dev, offset,
						      !!(flags & GPIOD_IS_OUT_ACTIVE));
	if (flags & GPIOD_IS_IN)
		return zx279133_gpio_direction_input(dev, offset);
	return 0;
}

static int zx279133_gpio_probe(struct udevice *dev)
{
	struct zx279133_gpio_priv *priv = dev_get_priv(dev);

	priv->base = dev_read_addr_ptr(dev);
	if (!priv->base)
		return -EINVAL;
	return 0;
}

static const struct dm_gpio_ops zx279133_gpio_ops = {
	.get_value		= zx279133_gpio_get_value,
	.set_value		= zx279133_gpio_set_value,
	.direction_input	= zx279133_gpio_direction_input,
	.direction_output	= zx279133_gpio_direction_output,
	.get_function		= zx279133_gpio_get_function,
	.set_flags		= zx279133_gpio_set_flags,
};

static const struct udevice_id zx279133_gpio_ids[] = {
	{ .compatible = "zte,zx279133-gpio" },
	{ }
};

U_BOOT_DRIVER(gpio_zx279133) = {
	.name		= "gpio_zx279133",
	.id		= UCLASS_GPIO,
	.of_match	= zx279133_gpio_ids,
	.ops		= &zx279133_gpio_ops,
	.probe		= zx279133_gpio_probe,
	.priv_auto	= sizeof(struct zx279133_gpio_priv),
};
