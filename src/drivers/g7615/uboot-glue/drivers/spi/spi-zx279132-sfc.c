// SPDX-License-Identifier: GPL-2.0-only
/*
 * ZTE ZX279132 SPI flash controller (SFC) U-Boot driver, PIO only.
 *
 * Ported from the ZWRT kernel driver drivers/spi/spi-zx279133-sfc.c
 * (patches-7.3/180-spi-zx279133-sfc.patch).  ZX279132 moves the
 * chip-select register to LSP0 + 0x3c bit 29; the SFC clocks/divider
 * are left as configured by the preceding stage (stock U-Boot).
 * Completion is polled instead of using the GIC interrupt.
 */
#include <asm/io.h>
#include <dm.h>
#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <spi.h>
#include <spi-mem.h>

/* 64-byte FIFO exposed as sixteen 32-bit words */
#define ZX_SFC_CTRL		0x04
#define ZX_SFC_TRIGGER		0x08
#define ZX_SFC_CFG		0x0c
#define ZX_SFC_MODE		0x10
#define ZX_SFC_FORMAT		0x14
#define ZX_SFC_LENGTH		0x18
#define ZX_SFC_ADDRESS		0x1c
#define ZX_SFC_COMMAND		0x20
#define ZX_SFC_IRQ_ENABLE	0x28
#define ZX_SFC_STATUS		0x2c
#define ZX_SFC_IRQ_STATUS	0x30
#define ZX_SFC_FIFO_STATUS	0x34
#define ZX_SFC_FIFO		0x38

#define ZX_SFC_CTRL_START	BIT(0)
#define ZX_SFC_MODE_DATA_OUT	BIT(0)
#define ZX_SFC_MODE_DATA_IN	BIT(1)
#define ZX_SFC_MODE_DUMMY	BIT(2)
#define ZX_SFC_MODE_ADDRESS	BIT(4)
#define ZX_SFC_STATUS_ERROR	0x36
#define ZX_SFC_FIFO_RX_COUNT	GENMASK(12, 8)
#define ZX_SFC_FIFO_TX_SPACE	GENMASK(20, 16)
#define ZX_SFC_IRQ_ALL		0x37

#define ZX_SFC_CFG_DEFAULT	0x0001c440
#define ZX_SFC_TIMEOUT_US	100000
#define ZX_SFC_DONE_TIMEOUT_MS	1000

/* LSP0 clock/CS registers */
#define ZX_LSP0_BASE		0x10d00000UL
#define ZX_LSP0_SFC_CLK		0x2c	/* bit0 pclk, bit1 wclk, div [14:11] RO */
#define ZX_LSP0_SFC_PCLK_GATE	BIT(0)
#define ZX_LSP0_SFC_WCLK_GATE	BIT(1)
#define ZX_LSP0_SPI_CS		0x3c	/* ZX279132: chip-select at 0x3c */
#define ZX_LSP0_SPI_CS0		BIT(29)	/* 0 selects CS0 */
#define ZX_TOPCRM_SPIFC_GATE	0x10e10038UL
#define ZX_TOPCRM_SPIFC_GATE_BIT	BIT(16)

struct zx279132_sfc_priv {
	void __iomem *base;
};

static inline u32 zx_sfc_read(struct zx279132_sfc_priv *sfc, unsigned int reg)
{
	return readl(sfc->base + reg);
}

static inline void zx_sfc_write(struct zx279132_sfc_priv *sfc, unsigned int reg,
				u32 value)
{
	writel(value, sfc->base + reg);
}

static void zx_sfc_handoff_clocks(void)
{
	void __iomem *clk = (void __iomem *)(ZX_LSP0_BASE + ZX_LSP0_SFC_CLK);
	void __iomem *gate = (void __iomem *)ZX_TOPCRM_SPIFC_GATE;
	u32 v;

	v = readl(clk);
	v |= ZX_LSP0_SFC_PCLK_GATE | ZX_LSP0_SFC_WCLK_GATE;
	writel(v, clk);

	v = readl(gate);
	v |= ZX_TOPCRM_SPIFC_GATE_BIT;
	writel(v, gate);
}

static void zx_sfc_select_cs0(void)
{
	void __iomem *cs = (void __iomem *)(ZX_LSP0_BASE + ZX_LSP0_SPI_CS);
	u32 v = readl(cs);

	v &= ~ZX_LSP0_SPI_CS0;
	writel(v, cs);
}

static int zx_sfc_wait_idle(struct zx279132_sfc_priv *sfc)
{
	int i;

	for (i = 0; i < ZX_SFC_TIMEOUT_US; i++) {
		if (!(zx_sfc_read(sfc, ZX_SFC_CTRL) & ZX_SFC_CTRL_START))
			return 0;
		udelay(1);
	}
	return -ETIMEDOUT;
}

static int zx_sfc_status_error(struct zx279132_sfc_priv *sfc)
{
	if (zx_sfc_read(sfc, ZX_SFC_STATUS) & ZX_SFC_STATUS_ERROR)
		return -EIO;
	return 0;
}

static int zx_sfc_wait_fifo(struct zx279132_sfc_priv *sfc, u32 mask)
{
	int i;

	for (i = 0; i < ZX_SFC_TIMEOUT_US; i++) {
		u32 value = zx_sfc_read(sfc, ZX_SFC_FIFO_STATUS);

		if ((value & mask) ||
		    (zx_sfc_read(sfc, ZX_SFC_STATUS) & ZX_SFC_STATUS_ERROR))
			break;
		udelay(1);
	}
	if (i == ZX_SFC_TIMEOUT_US)
		return -ETIMEDOUT;
	return zx_sfc_status_error(sfc);
}

static int zx_sfc_tx_pio(struct zx279132_sfc_priv *sfc, const u8 *buf,
			 unsigned int len)
{
	while (len) {
		u32 words;
		int ret;

		ret = zx_sfc_wait_fifo(sfc, ZX_SFC_FIFO_TX_SPACE);
		if (ret)
			return ret;

		words = FIELD_GET(ZX_SFC_FIFO_TX_SPACE,
				  zx_sfc_read(sfc, ZX_SFC_FIFO_STATUS));
		while (words-- && len) {
			u32 value = 0;
			unsigned int count = min_t(unsigned int, len,
						   sizeof(value));

			memcpy(&value, buf, count);
			zx_sfc_write(sfc, ZX_SFC_FIFO, value);
			buf += count;
			len -= count;
		}
	}
	return 0;
}

static int zx_sfc_rx_pio(struct zx279132_sfc_priv *sfc, u8 *buf,
			 unsigned int len)
{
	while (len) {
		u32 words;
		int ret;

		ret = zx_sfc_wait_fifo(sfc, ZX_SFC_FIFO_RX_COUNT);
		if (ret)
			return ret;

		words = FIELD_GET(ZX_SFC_FIFO_RX_COUNT,
				  zx_sfc_read(sfc, ZX_SFC_FIFO_STATUS));
		while (words-- && len) {
			u32 value = zx_sfc_read(sfc, ZX_SFC_FIFO);
			unsigned int count = min_t(unsigned int, len,
						   sizeof(value));

			memcpy(buf, &value, count);
			buf += count;
			len -= count;
		}
	}
	return 0;
}

static bool zx_sfc_supports_op(struct spi_slave *slave,
			       const struct spi_mem_op *op)
{
	if (!spi_mem_default_supports_op(slave, op))
		return false;

	/* The command phase is always one-bit on this controller. */
	if (op->cmd.nbytes != 1 || op->cmd.buswidth != 1 || op->cmd.dtr)
		return false;
	if (op->addr.nbytes > 4 || op->addr.dtr || op->dummy.dtr || op->data.dtr)
		return false;
	if (op->addr.buswidth != 0 && op->addr.buswidth != 1 &&
	    op->addr.buswidth != 2 && op->addr.buswidth != 4)
		return false;
	if (op->dummy.buswidth != 0 && op->dummy.buswidth != 1 &&
	    op->dummy.buswidth != 2 && op->dummy.buswidth != 4)
		return false;
	if (op->data.buswidth != 0 && op->data.buswidth != 1 &&
	    op->data.buswidth != 2 && op->data.buswidth != 4)
		return false;
	if (op->dummy.nbytes && op->dummy.buswidth > 1 &&
	    op->dummy.nbytes >= op->dummy.buswidth)
		return false;

	return true;
}

static int zx_sfc_adjust_op_size(struct spi_slave *slave,
				 struct spi_mem_op *op)
{
	/* PIO streams the FIFO while the command is active, so no size cap. */
	return 0;
}

static int zx_sfc_wait_done(struct zx279132_sfc_priv *sfc, u32 *irq_status)
{
	int i;

	for (i = 0; i < ZX_SFC_DONE_TIMEOUT_MS; i++) {
		u32 st = zx_sfc_read(sfc, ZX_SFC_IRQ_STATUS);

		if (st) {
			*irq_status |= st;
			zx_sfc_write(sfc, ZX_SFC_IRQ_STATUS, st);
			return 0;
		}
		if (!(zx_sfc_read(sfc, ZX_SFC_CTRL) & ZX_SFC_CTRL_START)) {
			st = zx_sfc_read(sfc, ZX_SFC_IRQ_STATUS);
			*irq_status |= st;
			return 0;
		}
		mdelay(1);
	}
	return -ETIMEDOUT;
}

static int zx_sfc_exec_op(struct spi_slave *slave,
			  const struct spi_mem_op *op)
{
	struct udevice *bus = slave->dev->parent;
	struct zx279132_sfc_priv *sfc = dev_get_priv(bus);
	u32 format = 0, mode = 0, irq_status = 0;
	unsigned int data_len = op->data.nbytes;
	int ret;

	if (!zx_sfc_supports_op(slave, op))
		return -EOPNOTSUPP;

	ret = zx_sfc_wait_idle(sfc);
	if (ret) {
		zx_sfc_write(sfc, ZX_SFC_TRIGGER, 0);
		zx_sfc_wait_idle(sfc);
		zx_sfc_write(sfc, ZX_SFC_IRQ_STATUS, 0xff);
		return ret;
	}

	zx_sfc_select_cs0();

	if (op->addr.nbytes) {
		format |= (op->addr.nbytes - 1) << 5;
		mode |= ZX_SFC_MODE_ADDRESS;
		if (op->addr.buswidth >= 2)
			format |= BIT(4);
	}

	if (op->dummy.nbytes) {
		unsigned int width = op->dummy.buswidth ?: 1;
		unsigned int whole = op->dummy.nbytes / width;
		unsigned int remainder = op->dummy.nbytes - whole;

		mode |= ZX_SFC_MODE_DUMMY;
		format |= (whole << 12) | (((remainder << 3) / width) << 8);
	}

	if (op->data.buswidth == 2)
		format |= 4;
	else if (op->data.buswidth == 4)
		format |= 5;

	if (op->data.dir == SPI_MEM_DATA_IN)
		mode |= ZX_SFC_MODE_DATA_IN;
	else if (op->data.dir == SPI_MEM_DATA_OUT)
		mode |= ZX_SFC_MODE_DATA_OUT;

	zx_sfc_write(sfc, ZX_SFC_TRIGGER, 1);
	zx_sfc_write(sfc, ZX_SFC_COMMAND, op->cmd.opcode);
	zx_sfc_write(sfc, ZX_SFC_CFG, ZX_SFC_CFG_DEFAULT);
	zx_sfc_write(sfc, ZX_SFC_MODE, mode);
	zx_sfc_write(sfc, ZX_SFC_FORMAT, format);
	zx_sfc_write(sfc, ZX_SFC_ADDRESS, (u32)op->addr.val);
	zx_sfc_write(sfc, ZX_SFC_LENGTH, data_len ? data_len - 1 : 0);
	zx_sfc_write(sfc, ZX_SFC_IRQ_STATUS, 0xff);
	zx_sfc_write(sfc, ZX_SFC_IRQ_ENABLE, ZX_SFC_IRQ_ALL);
	zx_sfc_write(sfc, ZX_SFC_CTRL, ZX_SFC_CTRL_START);

	if (op->data.dir == SPI_MEM_DATA_OUT && data_len)
		ret = zx_sfc_tx_pio(sfc, op->data.buf.out, data_len);
	else if (op->data.dir == SPI_MEM_DATA_IN && data_len)
		ret = zx_sfc_rx_pio(sfc, op->data.buf.in, data_len);

	if (!ret)
		ret = zx_sfc_wait_done(sfc, &irq_status);

	/* stop: quiesce IRQ, clear trigger, wait idle (ZWRT zx_sfc_stop) */
	zx_sfc_write(sfc, ZX_SFC_IRQ_ENABLE, 0);
	irq_status |= zx_sfc_read(sfc, ZX_SFC_IRQ_STATUS);
	zx_sfc_write(sfc, ZX_SFC_IRQ_STATUS, irq_status);
	zx_sfc_write(sfc, ZX_SFC_TRIGGER, 0);
	irq_status |= zx_sfc_read(sfc, ZX_SFC_IRQ_STATUS);
	zx_sfc_write(sfc, ZX_SFC_IRQ_STATUS, irq_status);
	if (zx_sfc_wait_idle(sfc))
		ret = ret ?: -ETIMEDOUT;

	if (!ret && (irq_status & ZX_SFC_STATUS_ERROR))
		ret = -EIO;
	if (!ret)
		ret = zx_sfc_status_error(sfc);

	return ret;
}

static const struct spi_controller_mem_ops zx_sfc_mem_ops = {
	.adjust_op_size = zx_sfc_adjust_op_size,
	.supports_op = zx_sfc_supports_op,
	.exec_op = zx_sfc_exec_op,
};

static int zx_sfc_probe(struct udevice *bus)
{
	struct zx279132_sfc_priv *sfc = dev_get_priv(bus);

	sfc->base = dev_remap_addr(bus);
	if (!sfc->base)
		return -EINVAL;

	zx_sfc_handoff_clocks();
	zx_sfc_select_cs0();

	/* Leave the controller idle and clear any stale status. */
	zx_sfc_write(sfc, ZX_SFC_IRQ_ENABLE, 0);
	zx_sfc_write(sfc, ZX_SFC_TRIGGER, 0);
	zx_sfc_write(sfc, ZX_SFC_IRQ_STATUS, 0xff);
	return zx_sfc_wait_idle(sfc);
}

static int zx_sfc_set_speed(struct udevice *bus, uint speed)
{
	/* Divider is read-only on ZX279132; keep the preceding stage's rate. */
	return 0;
}

static int zx_sfc_set_mode(struct udevice *bus, uint mode)
{
	return 0;
}

static const struct dm_spi_ops zx_sfc_ops = {
	.mem_ops = &zx_sfc_mem_ops,
	.set_speed = zx_sfc_set_speed,
	.set_mode = zx_sfc_set_mode,
};

static const struct udevice_id zx_sfc_ids[] = {
	{ .compatible = "zte,zx279132-sfc" },
	{ }
};

U_BOOT_DRIVER(zx279132_sfc) = {
	.name = "zx279132_sfc",
	.id = UCLASS_SPI,
	.of_match = zx_sfc_ids,
	.probe = zx_sfc_probe,
	.ops = &zx_sfc_ops,
	.priv_auto = sizeof(struct zx279132_sfc_priv),
};
