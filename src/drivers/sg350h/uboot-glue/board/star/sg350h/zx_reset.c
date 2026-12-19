// SPDX-License-Identifier: GPL-2.0+
/*
 * SG350H (ZX279133) SoC reset.
 *
 * U-Boot runs at EL3, so the generic PSCI sysreset driver cannot be used
 * (psci_probe() refuses to run at EL3).  Reset through the ZX279133 WDT0:
 * enable the WDT0 clock gates (LSP1+0x34 bit0/bit1), route the WDT0 reset
 * output to the SoC (topcrm_wdt 0x10e10208 bit4), then arm and lock the
 * watchdog (same sequence as the ZWRT kernel driver patch 140).
 */

#include <dm.h>
#include <sysreset.h>
#include <asm/io.h>
#include <linux/delay.h>

#define ZX_WDT_BASE		0x14f09000UL
#define ZX_WDT_CONFIG		0x04
#define ZX_WDT_LOAD		0x08
#define ZX_WDT_STATUS		0x10
#define ZX_WDT_FEED		0x18
#define ZX_WDT_LOCK		0x1c

#define ZX_WDT_KEY		0x12340000UL
#define ZX_WDT_CONFIG_VALUE	(ZX_WDT_KEY | 0x1f00)
#define ZX_WDT_FEED_MASK	0x3c
#define ZX_WDT_LOCKED		1
#define ZX_WDT_READY		2

/* ZWRT patch 100: LSP1 clock controller (0x14f00000), WDT0 clock control */
#define ZX_LSP1_WDT0_CLK	0x14f00034UL
#define ZX_WDT_PCLK_GATE	0x1
#define ZX_WDT_WCLK_GATE	0x2

/* ZWRT patch 140 / dts topcrm_wdt: syscon@10e10208 bit4 = WDT0 reset output */
#define ZX_TOPCRM_WDT		0x10e10208UL
#define ZX_TOPCRM_WDT_RST0	0x10

#define ZX_WDT_COUNT		1023	/* 32 kHz / 32 = 1024 Hz -> ~1 s */

void zx279133_soc_reset(void)
{
	u32 v;
	int i;

	/* WDT0 pclk + wclk gates on */
	v = readl((void *)ZX_LSP1_WDT0_CLK);
	writel(v | ZX_WDT_PCLK_GATE | ZX_WDT_WCLK_GATE, (void *)ZX_LSP1_WDT0_CLK);

	/* route WDT0 reset output to the SoC */
	v = readl((void *)ZX_TOPCRM_WDT);
	writel(v | ZX_TOPCRM_WDT_RST0, (void *)ZX_TOPCRM_WDT);

	/* unlock, configure divider, load count, feed, wait ready, lock */
	writel(ZX_WDT_KEY, (void *)(ZX_WDT_BASE + ZX_WDT_LOCK));
	writel(ZX_WDT_CONFIG_VALUE, (void *)(ZX_WDT_BASE + ZX_WDT_CONFIG));
	writel(ZX_WDT_KEY | ZX_WDT_COUNT, (void *)(ZX_WDT_BASE + ZX_WDT_LOAD));
	v = readl((void *)(ZX_WDT_BASE + ZX_WDT_FEED));
	writel(ZX_WDT_KEY | (v ^ ZX_WDT_FEED_MASK),
	       (void *)(ZX_WDT_BASE + ZX_WDT_FEED));

	for (i = 0; i < 10000; i++) {
		if (readl((void *)(ZX_WDT_BASE + ZX_WDT_STATUS)) & ZX_WDT_READY)
			break;
		udelay(1);
	}
	writel(ZX_WDT_KEY | ZX_WDT_LOCKED, (void *)(ZX_WDT_BASE + ZX_WDT_LOCK));

	/* wait for the watchdog expiry (up to ~3 s) */
	for (i = 0; i < 3000; i++)
		mdelay(1);
}

static int zx_sysreset_request(struct udevice *dev, enum sysreset_t type)
{
	if (type == SYSRESET_POWER_OFF)
		return -ENOSYS;

	zx279133_soc_reset();

	return -EINPROGRESS;
}

static struct sysreset_ops zx_sysreset_ops = {
	.request = zx_sysreset_request,
};

static const struct udevice_id zx_sysreset_ids[] = {
	{ .compatible = "zte,zx279133-sysreset" },
	{ }
};

U_BOOT_DRIVER(zx_sysreset) = {
	.name		= "zx279133-sysreset",
	.id		= UCLASS_SYSRESET,
	.of_match	= zx_sysreset_ids,
	.ops		= &zx_sysreset_ops,
	.flags		= DM_FLAG_PRE_RELOC,
};
