// SPDX-License-Identifier: GPL-2.0+

#include <asm/io.h>
#include <dm.h>
#include <dm/read.h>
#include <linux/bitops.h>
#include <linux/errno.h>
#include <serial.h>

/* ZX279133 remaps the PL011 data and flag registers. */
#define ZX_UART_DR	0x04
#define ZX_UART_FR	0x14
#define ZX_UART_RXFE	BIT(4)
#define ZX_UART_TXFF	BIT(5)
#define ZX_UART_TXFE	BIT(7)

struct zx_uart_priv {
	void __iomem *base;
};

static int zx_uart_probe(struct udevice *dev)
{
	struct zx_uart_priv *priv = dev_get_priv(dev);

	priv->base = dev_remap_addr(dev);
	return priv->base ? 0 : -EINVAL;
}

static int zx_uart_setbrg(struct udevice *dev, int baudrate)
{
	/* Preserve the preceding stage's UART divisor and line settings. */
	return baudrate == 115200 ? 0 : -EINVAL;
}

static int zx_uart_getc(struct udevice *dev)
{
	struct zx_uart_priv *priv = dev_get_priv(dev);

	if (readl(priv->base + ZX_UART_FR) & ZX_UART_RXFE)
		return -EAGAIN;
	return readl(priv->base + ZX_UART_DR) & 0xff;
}

static int zx_uart_putc(struct udevice *dev, const char ch)
{
	struct zx_uart_priv *priv = dev_get_priv(dev);

	if (readl(priv->base + ZX_UART_FR) & ZX_UART_TXFF)
		return -EAGAIN;
	writel((u8)ch, priv->base + ZX_UART_DR);
	return 0;
}

static int zx_uart_pending(struct udevice *dev, bool input)
{
	struct zx_uart_priv *priv = dev_get_priv(dev);
	u32 flags = readl(priv->base + ZX_UART_FR);

	return !(flags & (input ? ZX_UART_RXFE : ZX_UART_TXFE));
}

static const struct dm_serial_ops zx_uart_ops = {
	.setbrg = zx_uart_setbrg,
	.getc = zx_uart_getc,
	.putc = zx_uart_putc,
	.pending = zx_uart_pending,
};

static const struct udevice_id zx_uart_ids[] = {
	{ .compatible = "zte,zx279133-uart" },
	{ }
};

U_BOOT_DRIVER(zx279133_serial) = {
	.name = "zx279133_serial",
	.id = UCLASS_SERIAL,
	.of_match = zx_uart_ids,
	.probe = zx_uart_probe,
	.priv_auto = sizeof(struct zx_uart_priv),
	.ops = &zx_uart_ops,
};
