// SPDX-License-Identifier: GPL-2.0+
/* Internal GMII SMAC sequence from ZWRT patch 330. */

#include <asm/io.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/iopoll.h>
#include <phy.h>
#include "zx279133.h"

#define ZX_SOPC_GATE		0x00b8
#define ZX_SOPC_AUTO_GATE	BIT(4)
#define ZX_SOPC_DUPLEX		0x343f0
#define ZX_SMAC_ENABLE		(BIT(0) | BIT(1))

void zx279133_smac_link_down(void __iomem *nppt, unsigned int index)
{
	writel(0, nppt + ZX279133_SMAC_SOPC_SEND_ENABLE(index));
	clrbits_le32(nppt + ZX279133_SMAC_BASE(index), ZX_SMAC_ENABLE);
}

static void zx279133_smac_init(void __iomem *nppt, unsigned int index)
{
	void __iomem *smac = nppt + ZX279133_SMAC_BASE(index);
	void __iomem *reset = nppt + ZX279133_SYS_SOFT_RESET;
	void __iomem *runt = nppt + 0x34 + 4 * index;
	u32 value = readl(runt);

	setbits_le32(nppt + ZX279133_GEPHY_REFCLK_REG, ZX279133_GEPHY_REFCLK_25M);
	clrbits_le32(nppt + 0x14 + 4 * index, GENMASK(25, 23));
	writel((value ? value : 0x01010080) & ~BIT(18), runt);
	clrbits_le32(nppt + ZX_SOPC_GATE, ZX_SOPC_AUTO_GATE);
	writel(0, nppt + ZX279133_SMAC_SOPC_SEND_ENABLE(index));
	writel(0x00ba2200, smac);

	clrbits_le32(reset, ZX279133_SMAC_RESET_BIT(index));
	udelay(1750);
	setbits_le32(reset, ZX279133_SMAC_RESET_BIT(index));

	writel(0x00003fff, smac + 0x0004);
	writel(0x80000001, smac + 0x0008);
	writel(0xffff0006, smac + 0x0018);
	writel(0x00011200, smac + 0x00e0);
	setbits_le32(smac + 0x0b00, BIT(9));
	setbits_le32(smac + 0x0d00, BIT(1));
	setbits_le32(smac + 0x0d30, BIT(5));
	setbits_le32(nppt + ZX_SOPC_GATE, ZX_SOPC_AUTO_GATE);
}

/* Caller owns the shared NPPT and has enabled its working clocks. */
int zx279133_smac_link_up(void __iomem *nppt, unsigned int index,
			 int speed, int duplex)
{
	u32 config = 0x00fa2203 & ~GENMASK(15, 13);
	u32 ready;
	int ret;

	if (index < 1 || index > 3 ||
	    (duplex != DUPLEX_FULL && duplex != DUPLEX_HALF))
		return -EINVAL;

	switch (speed) {
	case SPEED_1000:
		break;
	case SPEED_100:
		config |= BIT(15) | BIT(14);
		break;
	case SPEED_10:
		config |= BIT(15);
		break;
	default:
		return -EINVAL;
	}
	if (duplex == DUPLEX_FULL)
		config |= BIT(13);

	zx279133_smac_init(nppt, index);
	clrbits_le32(nppt + ZX_SOPC_GATE, ZX_SOPC_AUTO_GATE);
	writel(config, nppt + ZX279133_SMAC_BASE(index));
	clrsetbits_le32(nppt + ZX_SOPC_DUPLEX, BIT(index),
			duplex == DUPLEX_HALF ? BIT(index) : 0);
	ret = readl_poll_timeout(nppt + ZX279133_SMAC_SOPC_READY(index),
				 ready, ready & BIT(0), 10000);
	if (ret) {
		zx279133_smac_link_down(nppt, index);
	} else {
		udelay(4300);
		writel(1, nppt + ZX279133_SMAC_SOPC_SEND_ENABLE(index));
	}
	setbits_le32(nppt + ZX_SOPC_GATE, ZX_SOPC_AUTO_GATE);
	return ret;
}
