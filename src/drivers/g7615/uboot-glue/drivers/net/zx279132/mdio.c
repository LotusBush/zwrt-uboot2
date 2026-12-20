// SPDX-License-Identifier: GPL-2.0+
/* ZTE ZX279132 MDIO controller, ported from ZWRT patch 250. */

#include <dm.h>
#include <miiphy.h>
#include <asm/io.h>
#include <mapmem.h>
#include <linux/bitfield.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <time.h>

#define ZX_MDIO_WRITE_DATA	0x04
#define ZX_MDIO_READ_DATA	0x08
#define ZX_MDIO_C45_REG		0x0c
#define ZX_MDIO_STATUS		0x10
#define ZX_MDIO_CONTROL		0x14
#define ZX_MDIO_DONE		BIT(0)

#define ZX_MDIO_REG		GENMASK(4, 0)
#define ZX_MDIO_PHY		GENMASK(9, 5)
#define ZX_MDIO_OP		GENMASK(11, 10)
#define ZX_MDIO_FACTORY_BIT12	BIT(12)
#define ZX_MDIO_C45		BIT(13)
#define ZX_MDIO_START		BIT(14)

#define ZX_MDIO_OP_C45_ADDR	0
#define ZX_MDIO_OP_WRITE	1
#define ZX_MDIO_OP_C22_READ	2
#define ZX_MDIO_OP_C45_READ	3
#define ZX_MDIO_TIMEOUT_US	10000

/* ZWRT patch 100: LSP1 MDIO0/1 clock-control offsets and bitfields. */
#define ZX_LSP1_BASE		0x14f00000UL
#define ZX_LSP1_MDIO0_CLK	0x04
#define ZX_LSP1_MDIO1_CLK	0x08
#define ZX_LSP1_MDIO_PCLK_GATE	BIT(0)
#define ZX_LSP1_MDIO_WCLK_GATE	BIT(1)
#define ZX_LSP1_MDIO_RESET	BIT(4)

struct zx279132_mdio_priv {
	void __iomem *base;
	void __iomem *lsp1;
	ulong clk_offset;
};

static int zx_mdio_transfer(struct zx279132_mdio_priv *priv, u32 control)
{
	ulong start = timer_get_us();

	writel(0, priv->base + ZX_MDIO_STATUS);
	writel(control | ZX_MDIO_START, priv->base + ZX_MDIO_CONTROL);
	while (!(readl(priv->base + ZX_MDIO_STATUS) & ZX_MDIO_DONE)) {
		if (timer_get_us() - start > ZX_MDIO_TIMEOUT_US) {
			writel(0, priv->base + ZX_MDIO_STATUS);
			writel(control, priv->base + ZX_MDIO_CONTROL);
			return -ETIMEDOUT;
		}
		udelay(50);
	}
	writel(0, priv->base + ZX_MDIO_STATUS);
	writel(control, priv->base + ZX_MDIO_CONTROL);
	return 0;
}

static int zx_mdio_read_c22(struct zx279132_mdio_priv *priv, int addr,
			    int reg)
{
	u32 control;
	int ret;

	if (addr < 0 || addr > 31 || reg < 0 || reg > 31)
		return -EINVAL;
	control = ZX_MDIO_FACTORY_BIT12 |
		  FIELD_PREP(ZX_MDIO_OP, ZX_MDIO_OP_C22_READ) |
		  FIELD_PREP(ZX_MDIO_PHY, addr) | FIELD_PREP(ZX_MDIO_REG, reg);
	ret = zx_mdio_transfer(priv, control);
	if (ret)
		return ret;
	return readl(priv->base + ZX_MDIO_READ_DATA) & 0xffff;
}

static int zx_mdio_write_c22(struct zx279132_mdio_priv *priv, int addr,
			     int reg, u16 val)
{
	u32 control;

	if (addr < 0 || addr > 31 || reg < 0 || reg > 31)
		return -EINVAL;
	writel(val, priv->base + ZX_MDIO_WRITE_DATA);
	control = ZX_MDIO_FACTORY_BIT12 |
		  FIELD_PREP(ZX_MDIO_OP, ZX_MDIO_OP_WRITE) |
		  FIELD_PREP(ZX_MDIO_PHY, addr) | FIELD_PREP(ZX_MDIO_REG, reg);
	return zx_mdio_transfer(priv, control);
}

static int zx_mdio_read_c45(struct zx279132_mdio_priv *priv, int addr,
			    int devad, int reg)
{
	u32 control;
	int ret;

	if (addr < 0 || addr > 31 || devad < 0 || devad > 31 ||
	    reg < 0 || reg > 0xffff)
		return -EINVAL;
	control = readl(priv->base + ZX_MDIO_CONTROL);
	control &= ~(ZX_MDIO_REG | ZX_MDIO_PHY | ZX_MDIO_OP | ZX_MDIO_START);
	control |= ZX_MDIO_C45 | ZX_MDIO_FACTORY_BIT12 |
		   FIELD_PREP(ZX_MDIO_PHY, addr) | FIELD_PREP(ZX_MDIO_REG, devad);
	writel(reg, priv->base + ZX_MDIO_C45_REG);
	ret = zx_mdio_transfer(priv, control |
			       FIELD_PREP(ZX_MDIO_OP, ZX_MDIO_OP_C45_ADDR));
	if (ret)
		return ret;
	ret = zx_mdio_transfer(priv, control |
			       FIELD_PREP(ZX_MDIO_OP, ZX_MDIO_OP_C45_READ));
	if (ret)
		return ret;
	return readl(priv->base + ZX_MDIO_READ_DATA) & 0xffff;
}

static int zx_mdio_write_c45(struct zx279132_mdio_priv *priv, int addr,
			     int devad, int reg, u16 val)
{
	u32 control;
	int ret;

	if (addr < 0 || addr > 31 || devad < 0 || devad > 31 ||
	    reg < 0 || reg > 0xffff)
		return -EINVAL;
	control = readl(priv->base + ZX_MDIO_CONTROL);
	control &= ~(ZX_MDIO_REG | ZX_MDIO_PHY | ZX_MDIO_OP | ZX_MDIO_START);
	control |= ZX_MDIO_C45 | ZX_MDIO_FACTORY_BIT12 |
		   FIELD_PREP(ZX_MDIO_PHY, addr) | FIELD_PREP(ZX_MDIO_REG, devad);
	writel(val, priv->base + ZX_MDIO_WRITE_DATA);
	writel(reg, priv->base + ZX_MDIO_C45_REG);
	ret = zx_mdio_transfer(priv, control |
			       FIELD_PREP(ZX_MDIO_OP, ZX_MDIO_OP_C45_ADDR));
	if (ret)
		return ret;
	return zx_mdio_transfer(priv, control |
				FIELD_PREP(ZX_MDIO_OP, ZX_MDIO_OP_WRITE));
}

static int zx_mdio_bus_read(struct udevice *dev, int addr, int devad, int reg)
{
	struct zx279132_mdio_priv *priv = dev_get_priv(dev);

	if (devad == MDIO_DEVAD_NONE)
		return zx_mdio_read_c22(priv, addr, reg);
	return zx_mdio_read_c45(priv, addr, devad, reg);
}

static int zx_mdio_bus_write(struct udevice *dev, int addr, int devad,
			     int reg, u16 val)
{
	struct zx279132_mdio_priv *priv = dev_get_priv(dev);

	if (devad == MDIO_DEVAD_NONE)
		return zx_mdio_write_c22(priv, addr, reg, val);
	return zx_mdio_write_c45(priv, addr, devad, reg, val);
}

static int zx_mdio_reset_at(struct zx279132_mdio_priv *priv)
{
	ulong clk_off = priv->clk_offset;
	u32 value;

	value = readl(priv->lsp1 + clk_off);
	writel(value & ~ZX_LSP1_MDIO_RESET, priv->lsp1 + clk_off);
	udelay(350); /* ZWRT patch 100: reset delay 300..400 us */
	writel(readl(priv->lsp1 + clk_off) | ZX_LSP1_MDIO_RESET,
	       priv->lsp1 + clk_off);
	udelay(350);
	return 0;
}

static int zx_mdio_reset(struct udevice *dev)
{
	return zx_mdio_reset_at(dev_get_priv(dev));
}

static const struct mdio_ops zx_mdio_ops = {
	.read = zx_mdio_bus_read,
	.write = zx_mdio_bus_write,
	.reset = zx_mdio_reset,
};

static int zx_mdio_probe(struct udevice *dev)
{
	struct zx279132_mdio_priv *priv = dev_get_priv(dev);
	priv->base = dev_read_addr_ptr(dev);
	if (!priv->base)
		return -EINVAL;
	/*
	 * ZWRT patch 100 places the MDIO0 controller at LSP1+0x04 and
	 * MDIO1 at LSP1+0x08. Bits 0/1 gate pclk/wclk; bit 4 is reset.
	 * Preserve the WCLK divider and all unrelated register bits.
	 */
	{
		fdt_addr_t addr = dev_read_addr(dev);
		u32 value;

		if (addr == 0x14f01000)
			priv->clk_offset = ZX_LSP1_MDIO0_CLK;
		else if (addr == 0x14f02000)
			priv->clk_offset = ZX_LSP1_MDIO1_CLK;
		else
			return -EINVAL;
		priv->lsp1 = map_physmem(ZX_LSP1_BASE, 0, MAP_NOCACHE);
		if (!priv->lsp1)
			return -ENOMEM;
		value = readl(priv->lsp1 + priv->clk_offset);
		writel(value | ZX_LSP1_MDIO_PCLK_GATE | ZX_LSP1_MDIO_WCLK_GATE,
		       priv->lsp1 + priv->clk_offset);
		zx_mdio_reset_at(priv);
	}
	return 0;
}

static int zx_mdio_remove(struct udevice *dev)
{
	return 0;
}

static const struct udevice_id zx_mdio_ids[] = {
	{ .compatible = "zte,zx279132-mdio" },
	{ }
};

U_BOOT_DRIVER(zx279132_mdio) = {
	.name = "zx279132_mdio",
	.id = UCLASS_MDIO,
	.of_match = zx_mdio_ids,
	.probe = zx_mdio_probe,
	.remove = zx_mdio_remove,
	.ops = &zx_mdio_ops,
	.priv_auto = sizeof(struct zx279132_mdio_priv),
};
