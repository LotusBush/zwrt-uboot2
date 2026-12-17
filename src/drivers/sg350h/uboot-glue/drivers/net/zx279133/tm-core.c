// SPDX-License-Identifier: GPL-2.0-only
/* ZX279133 reset, GREG and AXI setup from ZWRT zx279133-tm.c. */

#include <asm/io.h>
#include <asm/unaligned.h>
#include <linux/bitfield.h>
#include <linux/iopoll.h>
#include "zx279133.h"

#define ZX279133_GREG_BUFFER_SIZE	0x0068
#define ZX279133_GREG_BUFFER_USABLE	0x006c
#define ZX279133_GREG_RED_BUFFER_USABLE	0x20078
#define ZX279133_GREG_BUFFER_SIZE_VALUE	0x27800940
#define ZX279133_GREG_BUFFER_USABLE_VALUE 0x00000781
#define ZX279133_GREG_SMAC_RUNT_MASK	BIT(18)
#define ZX279133_GREG_SMAC6_RUNT_MASK	BIT(16)
#define ZX279133_GREG_XMAC_RUNT_MASK	0x00000410
#define ZX279133_GLOBAL_INIT_DONE	0x0080
#define ZX279133_GLOBAL_INIT_DONE_MASK	0x000001fd
#define ZX279133_SIPC_CFG		0x4000
#define ZX279133_SIPC_RX_SPA_MASK	GENMASK(2, 0)
#define ZX279133_SIPC_RX_SPA_VALUE	0x3
#define ZX279133_SIPC_RX_GAP		0x4010
#define ZX279133_SIPC_RX_GAP_VALUE	0x1042
#define ZX279133_SYS_SDET_RESET_N	BIT(4)
#define ZX279133_SYS_PON_RESET_N		BIT(31)
#define ZX279133_DMA_AXI_MODE		0x38000
#define ZX279133_DMA_AXI_RID0		0x38080
#define ZX279133_DMA_AXI_RID1		0x38084
#define ZX279133_DMA_AXI_WID		0x38088
#define ZX279133_DMA_RDSE_GAP		0x38398
#define ZX279133_DMA_AXI_MODE_BIT	BIT(21)
#define ZX279133_DMA_RDSE_GAP_MASK	GENMASK(14, 10)

#define ZX279133_BMU_ONU_REQUIRED_SIZE	0x012db800
#define ZX279133_BMU_BPPE_SIZE		0x00020000
#define ZX279133_BMU_ONU_NORMAL_COUNT	0x00001fe0
#define ZX279133_BMU_NORMAL_SIZE		0x00000840
#define ZX279133_BMU_JUMBO_COUNT		0x00000020
#define ZX279133_BMU_JUMBO_SIZE		0x00002600
#define ZX279133_BMU_JUMBO_BPPE_OFFSET	0x00010000
#define ZX279133_BMU_ENABLE		0x3c000
#define ZX279133_BMU_BPPI_THRESH		0x3c004
#define ZX279133_BMU_BPO_THRESH		0x3c008
#define ZX279133_BMU_BPPE_BASE		0x00054
#define ZX279133_BMU_JUMBO_BPPE_BASE	0x00058
#define ZX279133_BMU_DESC_BASE		0x0005c
#define ZX279133_BMU_NORMAL_BASE		0x00060
#define ZX279133_BMU_JUMBO_BASE		0x00064
#define ZX279133_BMU_BUFFER_SIZE		0x00068
#define ZX279133_BMU_NORMAL_CFG		0x3c048
#define ZX279133_BMU_JUMBO_CFG		0x3c04c
#define ZX279133_BMU_NORMAL_INDEX_MAX	0x3c058
#define ZX279133_BMU_JUMBO_INDEX_MAX	0x3c05c
#define ZX279133_BMU_NORMAL_RLS_CFG	0x3c060
#define ZX279133_BMU_JUMBO_RLS_CFG	0x3c064
#define ZX279133_BMU_NORMAL_COUNT_REG	0x20030
#define ZX279133_BMU_JUMBO_COUNT_REG	0x20034
#define ZX279133_BMU_USABLE_SIZE		0x20078
#define ZX279133_QMG_RAM_REQ		0x24000
#define ZX279133_QMG_RAM_DONE		0x24004
#define ZX279133_QMG_WATERMARK		0x24014
#define ZX279133_QMG_DESC_OUT		0x24018
#define ZX279133_QMG_WOE_OUT		0x24020
#define ZX279133_QMG_DESC_IN		0x24060
#define ZX279133_QMG_VR_GAP		0x24068
#define ZX279133_QMG_WOE_RED_WATERMARK	0x20088
#define ZX279133_QMG_RAM_MASK		GENMASK(4, 0)
#define ZX279133_QMG_LOW16_MASK		GENMASK(15, 0)
#define ZX279133_QMG_HIGH16_MASK		GENMASK(31, 16)
#define ZX279133_QMG_ENABLE_BIT		BIT(31)
#define ZX279133_QMG_VR_TOTAL_MASK	GENMASK(26, 18)
#define ZX279133_QMG_VR_UP_MASK		GENMASK(17, 9)
#define ZX279133_QMG_VR_DOWN_MASK	GENMASK(8, 0)

#define ZX279133_SOPC_CRC_PADDING	0x343c4
#define ZX279133_SOPC_FIFO_THRESHOLD	0x343d0
#define ZX279133_SOPC_CRC_PADDING_MASK	GENMASK(13, 0)
#define ZX279133_SOPC_FIFO_THRESHOLD_MASK 0x00001f1f
#define ZX279133_SOPC_FIFO_THRESHOLD_VALUE 2056
#define ZX279133_RED_CFG			0x20004
#define ZX279133_RED_IN_SHARE_MAX	0x20040
#define ZX279133_RED_UP_IN_SHARE_MAX	0x20060
#define ZX279133_RED_DOWN_IN_SHARE_MAX	0x20064
#define ZX279133_RED_ALL_OUT_SHARE_MAX	0x2006c
#define ZX279133_RED_DOWN_OUT_MAX	0x20070
#define ZX279133_RED_UP_OUT_MAX		0x20074
#define ZX279133_RED_DESC_WATERMARK	0x20084
#define ZX279133_RED_IDM_DESC_WATERMARK	0x20088
#define ZX279133_RED_CPU133_CFG		0x2024c
#define ZX279133_RED_IDM_IN_SHARE_MAX	0x20344
#define ZX279133_RED_WOE_IN_SHARE_MAX	0x20348
#define ZX279133_RED_WOE_OUT_SHARE_MAX	0x2034c
#define ZX279133_RED_CFG_MASK		GENMASK(7, 0)
#define ZX279133_RED_SHARE14_MASK	GENMASK(13, 0)
#define ZX279133_RED_SHARE15_MASK	GENMASK(14, 0)
#define ZX279133_RED_LOW16_MASK		GENMASK(15, 0)
#define ZX279133_RED_NP1_QUEUE_COUNT	6
#define ZX279133_RED_NP1_Q0_TH		0x20010
#define ZX279133_RED_NP1_Q1_TH		0x20354
#define ZX279133_RED_NP1_DESC_WM	0x20368
#define ZX279133_RED_NP1_ISU_TH		0x20260
#define ZX279133_RED_NP1_LEFT_MASK	GENMASK(29, 16)
#define ZX279133_RED_NP1_TH_MASK	GENMASK(13, 0)
#define ZX279133_RED_NP1_DESC_MASK	GENMASK(15, 0)
#define ZX279133_RED_NP1_LEFT_VALUE	20
#define ZX279133_RED_NP1_TH_VALUE	272
#define ZX279133_RED_NP1_DESC_VALUE	0x100
#define ZX279133_RED_NP1_ISU_VALUE	0x100
#define ZX279133_RED_IND_CMD		0x20014
#define ZX279133_RED_IND_DONE		0x20018
#define ZX279133_RED_IND_DATA		0x2001c
#define ZX279133_RED_IND_DONE_BIT	BIT(0)
#define ZX279133_RED_IND_RAM_ID_MASK	GENMASK(24, 22)
#define ZX279133_RED_AUTO_GATE_REG	0x00b8
#define ZX279133_RED_AUTO_GATE_BIT	BIT(10)
#define ZX279133_RED_QUEUE_COUNT	401

#define ZX279133_SSCH_CFG		0x2c000
#define ZX279133_SSCH_AGING_TIME		0x2c004
#define ZX279133_SSCH_IND_CMD		0x2c014
#define ZX279133_SSCH_IND_DONE		0x2c018
#define ZX279133_SSCH_IND_DATA		0x2c01c
#define ZX279133_SSCH_SPEND_BYTE		0x2c024
#define ZX279133_SSCH_FILL_TIME		0x2c028
#define ZX279133_SSCH_MODE0		0x2c02c
#define ZX279133_SSCH_MODE1		0x2c030
#define ZX279133_SSCH_QUEUE_ENABLE0	0x2c060
#define ZX279133_SSCH_QUEUE_ENABLE1	0x2c064
#define ZX279133_SSCH_FLAT_CFG_MASK	GENMASK(13, 0)
#define ZX279133_SSCH_IND_CMD_MASK	0xffc0007fU
#define ZX279133_SSCH_IND_DONE_BIT	BIT(0)
#define ZX279133_SSCH_PORT_COUNT		9
#define ZX279133_SSCH_QUEUE_COUNT	72
#define ZX279133_SSCH_SPEND_BYTE_MASK	(GENMASK(15, 8) | GENMASK(5, 0))
#define ZX279133_SSCH_FILL_TIME_MASK	GENMASK(17, 0)
#define ZX279133_WSCH_CFG		0x2c400
#define ZX279133_WSCH_SPEND_BYTE	0x2c440
#define ZX279133_WSCH_FILL_TIME		0x2c444
#define ZX279133_WSCH_NP1_FILL(q)	(0x2c460 + 4 * (q))
#define ZX279133_WSCH_NP1_MAX(q)	(0x2c490 + 4 * (q))
#define ZX279133_WSCH_QUEUE_SHARP_MASK	GENMASK(13, 2)
#define ZX279133_WSCH_SHARP_ENABLE	BIT(1)
#define ZX279133_WSCH_SPEND_BYTE_MASK	GENMASK(15, 0)
#define ZX279133_WSCH_SPEND_BYTE_VALUE	0x1818
#define ZX279133_WSCH_FILL_TIME_MASK	GENMASK(17, 0)
#define ZX279133_WSCH_NP1_FILL_MASK	GENMASK(20, 0)
#define ZX279133_WSCH_NP1_MAX_MASK	GENMASK(21, 0)
#define ZX279133_WOE_SCH_CFG		0x2c800
#define ZX279133_WOE_SCH_FILL_TIME	0x2c828
#define ZX279133_WOE_SCH_SHARP_ENABLE	BIT(0)
#define ZX279133_WOE_SCH_FILL_TIME_MASK	GENMASK(17, 0)
#define ZX279133_SCH_AUTO_GATE_REG	0x00b8
#define ZX279133_SCH_AUTO_GATE_BIT	BIT(6)

static int zx279133_np_reset_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	u32 value;
	int ret;

	value = readl(base + ZX279133_SYS_SOFT_RESET);
	value &= ~ZX279133_SYS_SDET_RESET_N;
	writel(value, base + ZX279133_SYS_SOFT_RESET);
	udelay(400);

	value &= ~ZX279133_SYS_PON_RESET_N;
	writel(value, base + ZX279133_SYS_SOFT_RESET);
	udelay(400);
	value |= ZX279133_SYS_PON_RESET_N;
	writel(value, base + ZX279133_SYS_SOFT_RESET);

	state->sipc_saved[0] = readl(base + ZX279133_SIPC_CFG);
	state->sipc_saved[1] = readl(base + ZX279133_SIPC_RX_GAP);
	state->np_reset_prepared = true;
	writel((state->sipc_saved[0] & ~ZX279133_SIPC_RX_SPA_MASK) |
	       ZX279133_SIPC_RX_SPA_VALUE, base + ZX279133_SIPC_CFG);
	writel(ZX279133_SIPC_RX_GAP_VALUE, base + ZX279133_SIPC_RX_GAP);

	ret = readl_poll_sleep_timeout(base + ZX279133_GLOBAL_INIT_DONE,
					value,
					(value & ZX279133_GLOBAL_INIT_DONE_MASK) ==
					ZX279133_GLOBAL_INIT_DONE_MASK,
					100, 40000);
	udelay(200);
	value = readl(base + ZX279133_SYS_SOFT_RESET);
	writel(value | ZX279133_SYS_SDET_RESET_N,
	       base + ZX279133_SYS_SOFT_RESET);
	return ret;
}

static void zx279133_np_reset_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	if (!state->np_reset_prepared)
		return;

	writel(state->sipc_saved[0], base + ZX279133_SIPC_CFG);
	writel(state->sipc_saved[1], base + ZX279133_SIPC_RX_GAP);
	state->np_reset_prepared = false;
}

static const u32 zx279133_greg_offsets[] = {
	ZX279133_GREG_BUFFER_SIZE,
	ZX279133_GREG_BUFFER_USABLE,
	ZX279133_GREG_RED_BUFFER_USABLE,
	0x0034,
	0x0038,
	0x003c,
	0x0040,
	0x004c,
	0x00d0,
	0x00d4,
};

static void zx279133_greg_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx279133_greg_offsets); i++)
		state->greg_saved[i] = readl(base + zx279133_greg_offsets[i]);

	writel(ZX279133_GREG_BUFFER_SIZE_VALUE,
	       base + ZX279133_GREG_BUFFER_SIZE);
	writel(ZX279133_GREG_BUFFER_USABLE_VALUE,
	       base + ZX279133_GREG_BUFFER_USABLE);
	writel(ZX279133_GREG_BUFFER_USABLE_VALUE,
	       base + ZX279133_GREG_RED_BUFFER_USABLE);
	for (i = 3; i < 7; i++)
		writel(state->greg_saved[i] | ZX279133_GREG_SMAC_RUNT_MASK,
		       base + zx279133_greg_offsets[i]);
	writel(state->greg_saved[7] | ZX279133_GREG_SMAC6_RUNT_MASK,
	       base + zx279133_greg_offsets[7]);
	for (i = 8; i < ARRAY_SIZE(zx279133_greg_offsets); i++)
		writel(state->greg_saved[i] | ZX279133_GREG_XMAC_RUNT_MASK,
		       base + zx279133_greg_offsets[i]);
	state->greg_prepared = true;
}

static void zx279133_greg_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->greg_prepared)
		return;

	for (i = 0; i < ARRAY_SIZE(zx279133_greg_offsets); i++)
		writel(state->greg_saved[i], base + zx279133_greg_offsets[i]);
	state->greg_prepared = false;
}

static const u32 zx279133_dma_offsets[] = {
	ZX279133_DMA_AXI_MODE,
	ZX279133_DMA_AXI_RID0,
	ZX279133_DMA_AXI_RID1,
	ZX279133_DMA_AXI_WID,
	ZX279133_DMA_RDSE_GAP,
};

static void zx279133_dma_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx279133_dma_offsets); i++)
		state->dma_saved[i] = readl(base + zx279133_dma_offsets[i]);

	writel(state->dma_saved[0] & ~ZX279133_DMA_AXI_MODE_BIT,
	       base + ZX279133_DMA_AXI_MODE);
	writel(0x000c0b0a, base + ZX279133_DMA_AXI_RID0);
	writel(0x000f0e0d, base + ZX279133_DMA_AXI_RID1);
	writel(0x000e0c0b, base + ZX279133_DMA_AXI_WID);
	writel((state->dma_saved[4] & ~ZX279133_DMA_RDSE_GAP_MASK) |
	       FIELD_PREP(ZX279133_DMA_RDSE_GAP_MASK, 8),
	       base + ZX279133_DMA_RDSE_GAP);
	state->dma_prepared = true;
}

static void zx279133_dma_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->dma_prepared)
		return;

	for (i = 0; i < ARRAY_SIZE(zx279133_dma_offsets); i++)
		writel(state->dma_saved[i], base + zx279133_dma_offsets[i]);
	state->dma_prepared = false;
}

static const u32 zx279133_bmu_offsets[] = {
	ZX279133_BMU_ENABLE,
	ZX279133_BMU_BPPI_THRESH,
	ZX279133_BMU_BPO_THRESH,
	ZX279133_BMU_BPPE_BASE,
	ZX279133_BMU_JUMBO_BPPE_BASE,
	ZX279133_BMU_DESC_BASE,
	ZX279133_BMU_NORMAL_BASE,
	ZX279133_BMU_JUMBO_BASE,
	ZX279133_BMU_BUFFER_SIZE,
	ZX279133_BMU_NORMAL_CFG,
	ZX279133_BMU_JUMBO_CFG,
	ZX279133_BMU_NORMAL_INDEX_MAX,
	ZX279133_BMU_JUMBO_INDEX_MAX,
	ZX279133_BMU_NORMAL_RLS_CFG,
	ZX279133_BMU_JUMBO_RLS_CFG,
	ZX279133_BMU_NORMAL_COUNT_REG,
	ZX279133_BMU_JUMBO_COUNT_REG,
	ZX279133_BMU_USABLE_SIZE,
};

static void zx279133_bmu_prepare(void __iomem *base, struct zx279133_tm_core *state,
				 const struct zx279133_dma_window *region)
{
	u32 normal_count = ZX279133_BMU_ONU_NORMAL_COUNT;
	phys_addr_t normal_base = region->phys + ZX279133_BMU_BPPE_SIZE;
	phys_addr_t jumbo_base = normal_base +
		(phys_addr_t)normal_count * ZX279133_BMU_NORMAL_SIZE;
	phys_addr_t desc_base = jumbo_base +
		ZX279133_BMU_JUMBO_COUNT * ZX279133_BMU_JUMBO_SIZE;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx279133_bmu_offsets); i++)
		state->bmu_saved[i] = readl(base + zx279133_bmu_offsets[i]);

	writel(0, base + ZX279133_BMU_ENABLE);
	for (i = 0; i < normal_count; i++)
		put_unaligned_be16(i, (u8 *)region->cpu + 2 * i);
	for (i = 0; i < ZX279133_BMU_JUMBO_COUNT; i++)
		put_unaligned_be16(i, (u8 *)region->cpu + ZX279133_BMU_JUMBO_BPPE_OFFSET +
				   2 * i);
	/* Publish both BPPE tables before enabling the BMU. */
	region->publish(region->cpu, ZX279133_BMU_BPPE_SIZE);
	wmb();

	writel(0x0104c040, base + ZX279133_BMU_BPPI_THRESH);
	writel(0x0104c040, base + ZX279133_BMU_BPO_THRESH);
	writel(lower_32_bits(region->phys),
	       base + ZX279133_BMU_BPPE_BASE);
	writel(lower_32_bits(region->phys + ZX279133_BMU_JUMBO_BPPE_OFFSET),
	       base + ZX279133_BMU_JUMBO_BPPE_BASE);
	writel(lower_32_bits(desc_base), base + ZX279133_BMU_DESC_BASE);
	writel(lower_32_bits(normal_base), base + ZX279133_BMU_NORMAL_BASE);
	writel(lower_32_bits(jumbo_base), base + ZX279133_BMU_JUMBO_BASE);
	writel(ZX279133_BMU_NORMAL_SIZE |
	       ZX279133_BMU_JUMBO_SIZE << 16,
	       base + ZX279133_BMU_BUFFER_SIZE);
	writel(normal_count << 16,
	       base + ZX279133_BMU_NORMAL_CFG);
	writel(ZX279133_BMU_JUMBO_COUNT << 16,
	       base + ZX279133_BMU_JUMBO_CFG);
	writel((normal_count >> 5) - 1,
	       base + ZX279133_BMU_NORMAL_INDEX_MAX);
	writel((ZX279133_BMU_JUMBO_COUNT >> 5) - 1,
	       base + ZX279133_BMU_JUMBO_INDEX_MAX);
	writel(normal_count << 16,
	       base + ZX279133_BMU_NORMAL_RLS_CFG);
	writel(ZX279133_BMU_JUMBO_COUNT << 16,
	       base + ZX279133_BMU_JUMBO_RLS_CFG);
	writel(normal_count,
	       base + ZX279133_BMU_NORMAL_COUNT_REG);
	writel(ZX279133_BMU_JUMBO_COUNT,
	       base + ZX279133_BMU_JUMBO_COUNT_REG);
	writel(ZX279133_GREG_BUFFER_USABLE_VALUE,
	       base + ZX279133_BMU_USABLE_SIZE);
	writel(1, base + ZX279133_BMU_ENABLE);
	writel(0x01058080, base + ZX279133_BMU_BPPI_THRESH);
	state->bmu_prepared = true;
}

static void zx279133_bmu_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->bmu_prepared)
		return;

	writel(0, base + ZX279133_BMU_ENABLE);
	for (i = 1; i < ARRAY_SIZE(zx279133_bmu_offsets); i++)
		writel(state->bmu_saved[i], base + zx279133_bmu_offsets[i]);
	writel(state->bmu_saved[0], base + ZX279133_BMU_ENABLE);
	state->bmu_prepared = false;
}

static const u32 zx279133_qmg_offsets[] = {
	ZX279133_QMG_WOE_RED_WATERMARK,
	ZX279133_QMG_WATERMARK,
	ZX279133_QMG_DESC_OUT,
	ZX279133_QMG_WOE_OUT,
	ZX279133_QMG_DESC_IN,
	ZX279133_QMG_VR_GAP,
	ZX279133_QMG_RAM_REQ,
};

static int zx279133_qmg_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	u32 ram_mask = ZX279133_QMG_RAM_MASK;
	u32 woe_red_wm = 0x5e00;
	u32 wm_hi = 0x2bb8;
	u32 wm_lo = 0x2fa0;
	u32 desc_out = 0x4e00;
	u32 woe_out = 0x0fa0;
	u32 desc_in_hi = 0x4000;
	u32 desc_in_lo = 0x3000;
	u32 value;
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(zx279133_qmg_offsets); i++) {
		state->qmg_saved[i] = readl(base + zx279133_qmg_offsets[i]);
	}
	state->qmg_prepared = true;

	writel((state->qmg_saved[0] & ~ZX279133_QMG_HIGH16_MASK) |
	       FIELD_PREP(ZX279133_QMG_HIGH16_MASK, woe_red_wm),
	       base + ZX279133_QMG_WOE_RED_WATERMARK);
	writel(FIELD_PREP(ZX279133_QMG_HIGH16_MASK, wm_hi) |
	       FIELD_PREP(ZX279133_QMG_LOW16_MASK, wm_lo),
	       base + ZX279133_QMG_WATERMARK);
	writel((state->qmg_saved[2] &
		~(ZX279133_QMG_ENABLE_BIT | ZX279133_QMG_LOW16_MASK)) |
	       ZX279133_QMG_ENABLE_BIT |
	       FIELD_PREP(ZX279133_QMG_LOW16_MASK, desc_out),
	       base + ZX279133_QMG_DESC_OUT);
	writel((state->qmg_saved[3] &
		~(ZX279133_QMG_ENABLE_BIT | ZX279133_QMG_LOW16_MASK)) |
	       ZX279133_QMG_ENABLE_BIT |
	       FIELD_PREP(ZX279133_QMG_LOW16_MASK, woe_out),
	       base + ZX279133_QMG_WOE_OUT);
	writel(FIELD_PREP(ZX279133_QMG_HIGH16_MASK, desc_in_hi) |
	       FIELD_PREP(ZX279133_QMG_LOW16_MASK, desc_in_lo),
	       base + ZX279133_QMG_DESC_IN);
	writel(FIELD_PREP(ZX279133_QMG_VR_TOTAL_MASK, 70) |
	       FIELD_PREP(ZX279133_QMG_VR_UP_MASK, 20) |
	       FIELD_PREP(ZX279133_QMG_VR_DOWN_MASK, 50),
	       base + ZX279133_QMG_VR_GAP);
	writel((state->qmg_saved[6] & ~ram_mask) | ram_mask,
	       base + ZX279133_QMG_RAM_REQ);

	ret = readl_poll_sleep_timeout(base + ZX279133_QMG_RAM_DONE,
					value,
					(value & ram_mask) == ram_mask,
					1, 1000);
	return ret;
}

static void zx279133_qmg_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->qmg_prepared)
		return;

	for (i = 0; i < ARRAY_SIZE(zx279133_qmg_offsets); i++) {
		writel(state->qmg_saved[i], base + zx279133_qmg_offsets[i]);
	}
	state->qmg_prepared = false;
}

static void zx279133_sopc_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	state->sopc_saved[0] = readl(base + ZX279133_SOPC_CRC_PADDING);
	state->sopc_saved[1] = readl(base + ZX279133_SOPC_FIFO_THRESHOLD);

	writel(state->sopc_saved[0] & ~ZX279133_SOPC_CRC_PADDING_MASK,
	       base + ZX279133_SOPC_CRC_PADDING);
	writel((state->sopc_saved[1] & ~ZX279133_SOPC_FIFO_THRESHOLD_MASK) |
	       (ZX279133_SOPC_FIFO_THRESHOLD_VALUE &
		ZX279133_SOPC_FIFO_THRESHOLD_MASK),
	       base + ZX279133_SOPC_FIFO_THRESHOLD);
	state->sopc_prepared = true;
}

static void zx279133_sopc_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	if (!state->sopc_prepared)
		return;

	writel(state->sopc_saved[0], base + ZX279133_SOPC_CRC_PADDING);
	writel(state->sopc_saved[1], base + ZX279133_SOPC_FIFO_THRESHOLD);
	state->sopc_prepared = false;
}

static const u32 zx279133_red_offsets[] = {
	ZX279133_RED_CFG,
	ZX279133_RED_IN_SHARE_MAX,
	ZX279133_RED_CPU133_CFG,
	ZX279133_RED_IDM_IN_SHARE_MAX,
	ZX279133_RED_WOE_IN_SHARE_MAX,
	ZX279133_RED_UP_IN_SHARE_MAX,
	ZX279133_RED_DOWN_IN_SHARE_MAX,
	ZX279133_RED_UP_OUT_MAX,
	ZX279133_RED_DOWN_OUT_MAX,
	ZX279133_RED_ALL_OUT_SHARE_MAX,
	ZX279133_RED_WOE_OUT_SHARE_MAX,
	ZX279133_RED_DESC_WATERMARK,
	ZX279133_RED_IDM_DESC_WATERMARK,
};

static const u32 zx279133_red_np1_offsets[] = {
	ZX279133_RED_NP1_Q0_TH,
	ZX279133_RED_NP1_Q1_TH + 0x00,
	ZX279133_RED_NP1_Q1_TH + 0x04,
	ZX279133_RED_NP1_Q1_TH + 0x08,
	ZX279133_RED_NP1_Q1_TH + 0x0c,
	ZX279133_RED_NP1_Q1_TH + 0x10,
	ZX279133_RED_NP1_DESC_WM + 0x00,
	ZX279133_RED_NP1_DESC_WM + 0x04,
	ZX279133_RED_NP1_DESC_WM + 0x08,
	ZX279133_RED_NP1_DESC_WM + 0x0c,
	ZX279133_RED_NP1_DESC_WM + 0x10,
	ZX279133_RED_NP1_DESC_WM + 0x14,
	ZX279133_RED_NP1_ISU_TH + 0x00,
	ZX279133_RED_NP1_ISU_TH + 0x04,
	ZX279133_RED_NP1_ISU_TH + 0x08,
	ZX279133_RED_NP1_ISU_TH + 0x0c,
	ZX279133_RED_NP1_ISU_TH + 0x10,
	ZX279133_RED_NP1_ISU_TH + 0x14,
};

/* red_ind_write(): gate the auto-gate, wait idle, command, data words. */
static int zx279133_red_ind_write(void __iomem *base, u32 ram_id,
				   u32 addr, const u32 *data, unsigned int count)
{
	u32 gate = readl(base + ZX279133_RED_AUTO_GATE_REG);
	u32 val;
	unsigned int i;
	int ret;

	if (gate & ZX279133_RED_AUTO_GATE_BIT)
		writel(gate & ~ZX279133_RED_AUTO_GATE_BIT,
		       base + ZX279133_RED_AUTO_GATE_REG);

	ret = readl_poll_sleep_timeout(base + ZX279133_RED_IND_DONE, val,
				     val & ZX279133_RED_IND_DONE_BIT, 10, 200);
	if (ret)
		goto restore;

	writel(addr | FIELD_PREP(ZX279133_RED_IND_RAM_ID_MASK, ram_id),
	       base + ZX279133_RED_IND_CMD);
	for (i = count; i > 0; i--)
		writel(data[i - 1],
		       base + ZX279133_RED_IND_DATA + 4 * (i - 1));

restore:
	writel(gate, base + ZX279133_RED_AUTO_GATE_REG);
	return ret;
}

/*
 * F7005MV3 np.ko red_init (0xdb7b0) + red_np1_config(256, 256) (0x54134):
 * program all 6 NP1 loopback queues (0..5) with Q_TH = 272, DESC_WM = 0x100,
 * and LEFT_ISU_TH = (20 << 16) | 0x100 so IPv6 SDT 0x0d Pass 1 (QID 7 ->
 * RED 399) never deadlocks on cold-reset-zero descriptor watermarks.
 */
static void zx279133_red_np1_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i, q;

	for (i = 0; i < ARRAY_SIZE(zx279133_red_np1_offsets); i++)
		state->red_np1_saved[i] =
			readl(base + zx279133_red_np1_offsets[i]);

	writel((state->red_np1_saved[0] & ~ZX279133_RED_NP1_TH_MASK) |
	       ZX279133_RED_NP1_TH_VALUE,
	       base + ZX279133_RED_NP1_Q0_TH);
	for (q = 1; q < ZX279133_RED_NP1_QUEUE_COUNT; q++)
		writel((state->red_np1_saved[q] & ~ZX279133_RED_NP1_TH_MASK) |
		       ZX279133_RED_NP1_TH_VALUE,
		       base + ZX279133_RED_NP1_Q1_TH + 4 * (q - 1));
	for (q = 0; q < ZX279133_RED_NP1_QUEUE_COUNT; q++)
		writel((state->red_np1_saved[6 + q] &
			~ZX279133_RED_NP1_DESC_MASK) |
		       ZX279133_RED_NP1_DESC_VALUE,
		       base + ZX279133_RED_NP1_DESC_WM + 4 * q);
	for (q = 0; q < ZX279133_RED_NP1_QUEUE_COUNT; q++)
		writel((state->red_np1_saved[12 + q] &
			~(ZX279133_RED_NP1_LEFT_MASK |
			  ZX279133_RED_NP1_TH_MASK)) |
		       FIELD_PREP(ZX279133_RED_NP1_LEFT_MASK,
				  ZX279133_RED_NP1_LEFT_VALUE) |
		       ZX279133_RED_NP1_ISU_VALUE,
		       base + ZX279133_RED_NP1_ISU_TH + 4 * q);
}

static void zx279133_red_np1_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx279133_red_np1_offsets); i++)
		writel(state->red_np1_saved[i],
		       base + zx279133_red_np1_offsets[i]);
}

/* tm_red_buffer_initial(): 401-queue RED buffer configuration. */
static int zx279133_red_buffer_prepare(void __iomem *base)
{
	static const u32 buffer_cfg[4] = {
		0xff803fff, 0x0100ff80, 0x00100200, 0x00000020,
	};
	u32 in_guard;
	u32 in_max;
	u32 out_max;
	u32 word;
	unsigned int q;
	int ret;

	for (q = 0; q < ZX279133_RED_QUEUE_COUNT - 1; q++) {
		in_guard = 0x20;
		in_max = 0x0834;
		out_max = 0x0c00;
		if (q >= 320 && q < 360) {
			in_guard = 0x40;
			in_max = 0x0200;
			out_max = 0x0e00;
		} else if (q >= 360 && q < 376) {
			in_guard = 0x80;
			in_max = 0x0400;
			out_max = 0x0e00;
		}

		word = 0x20 | (out_max << 12);
		ret = zx279133_red_ind_write(base, 0, q, &word, 1);
		if (ret)
			return ret;
		word = in_guard | (in_max << 14);
		ret = zx279133_red_ind_write(base, 2, q, &word, 1);
		if (ret)
			return ret;
		ret = zx279133_red_ind_write(base, 4, q, buffer_cfg, 4);
		if (ret)
			return ret;
	}

	q = ZX279133_RED_QUEUE_COUNT - 1;
	word = 0x0080 << 12;
	ret = zx279133_red_ind_write(base, 0, q, &word, 1);
	if (ret)
		return ret;
	word = 0x20 | (0x0400 << 14);
	ret = zx279133_red_ind_write(base, 2, q, &word, 1);
	if (ret)
		return ret;
	return zx279133_red_ind_write(base, 4, q, buffer_cfg, 4);
}

static int zx279133_red_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	const u32 in_share_max = 0x1400;
	const u32 up_in_share_max = 0x1200;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx279133_red_offsets); i++)
		state->red_saved[i] = readl(base + zx279133_red_offsets[i]);

	writel((state->red_saved[0] & ~ZX279133_RED_CFG_MASK) | 0x7e,
	       base + ZX279133_RED_CFG);
	writel((state->red_saved[1] & ~ZX279133_RED_SHARE14_MASK) | in_share_max,
	       base + ZX279133_RED_IN_SHARE_MAX);
	writel(0x000a0001, base + ZX279133_RED_CPU133_CFG);
	writel((state->red_saved[3] & ~ZX279133_RED_SHARE15_MASK) | 0x500,
	       base + ZX279133_RED_IDM_IN_SHARE_MAX);
	writel((state->red_saved[4] & ~ZX279133_RED_SHARE15_MASK) | 0x500,
	       base + ZX279133_RED_WOE_IN_SHARE_MAX);
	writel((state->red_saved[5] & ~ZX279133_RED_SHARE14_MASK) |
	       up_in_share_max, base + ZX279133_RED_UP_IN_SHARE_MAX);
	writel((state->red_saved[6] & ~ZX279133_RED_SHARE14_MASK) | 0x400,
	       base + ZX279133_RED_DOWN_IN_SHARE_MAX);
	writel((state->red_saved[7] & ~ZX279133_RED_LOW16_MASK) | 0x1000,
	       base + ZX279133_RED_UP_OUT_MAX);
	writel((state->red_saved[8] & ~ZX279133_RED_LOW16_MASK) | 0x3000,
	       base + ZX279133_RED_DOWN_OUT_MAX);
	writel((state->red_saved[9] & ~ZX279133_RED_LOW16_MASK) | 0x4000,
	       base + ZX279133_RED_ALL_OUT_SHARE_MAX);
	writel((state->red_saved[10] & ~ZX279133_RED_SHARE15_MASK) | 0x3000,
	       base + ZX279133_RED_WOE_OUT_SHARE_MAX);
	writel(0x60002000, base + ZX279133_RED_DESC_WATERMARK);
	writel((state->red_saved[12] & ~ZX279133_RED_LOW16_MASK) | 0x500,
	       base + ZX279133_RED_IDM_DESC_WATERMARK);
	zx279133_red_np1_prepare(base, state);
	state->red_prepared = true;
	return zx279133_red_buffer_prepare(base);
}

static void zx279133_red_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->red_prepared)
		return;
	for (i = 0; i < ARRAY_SIZE(zx279133_red_offsets); i++)
		writel(state->red_saved[i], base + zx279133_red_offsets[i]);
	zx279133_red_np1_restore(base, state);
	state->red_prepared = false;
}

static const u32 zx279133_ssch_offsets[] = {
	ZX279133_SSCH_CFG,
	ZX279133_SSCH_SPEND_BYTE,
	ZX279133_SSCH_FILL_TIME,
	ZX279133_SSCH_AGING_TIME,
	ZX279133_SSCH_MODE0,
	ZX279133_SSCH_MODE1,
	ZX279133_SSCH_QUEUE_ENABLE0,
	ZX279133_SSCH_QUEUE_ENABLE1,
};

/*
 * OEM np.ko:ssch_ind_write (0x5ae14): command precedes data (poll 0x2c018
 * BIT(0) -> write 0x2c014 -> poll 0x2c018 BIT(0) -> write 0x2c01c), serialized
 * under np_ind_lock with 0x00b8 BIT(6) scheduler auto-gate cleared.
 */
static int zx279133_ssch_ind_write_locked(void __iomem *base, u8 ram,
					  u8 index, u32 val)
{
	u32 cmd, status;
	int ret;

	ret = readl_poll_sleep_timeout(base + ZX279133_SSCH_IND_DONE,
					status,
					status & ZX279133_SSCH_IND_DONE_BIT,
					1, 1000);
	if (ret)
		return ret;

	cmd = (readl(base + ZX279133_SSCH_IND_CMD) &
	       ~ZX279133_SSCH_IND_CMD_MASK) |
	      ((u32)(ram & 0xfU) << 22) | (index & 0x7fU);
	writel(cmd, base + ZX279133_SSCH_IND_CMD);

	ret = readl_poll_sleep_timeout(base + ZX279133_SSCH_IND_DONE,
					status,
					status & ZX279133_SSCH_IND_DONE_BIT,
					1, 1000);
	if (ret)
		return ret;

	writel(val, base + ZX279133_SSCH_IND_DATA);
	return 0;
}

static int zx279133_ssch_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;
	u32 gate;
	int ret = 0;

	for (i = 0; i < ARRAY_SIZE(zx279133_ssch_offsets); i++)
		state->ssch_saved[i] = readl(base + zx279133_ssch_offsets[i]);
	state->ssch_prepared = true;

	/*
	 * SoC-level cold-start initialization across all boards (SR1010,
	 * SR1010 Max, and PON ONUs) without relying on U-Boot residuals:
	 *  - Quiesce global shaper BIT(0)=0 and clear all per-port/per-queue
	 *    shapers (0x2c000 BIT(11:2)=0, 0x2c060=0, 0x2c064=0) while loading
	 *    indirect RAMs, with SP mode cleared (MODE0=0, MODE1=0 = pure DWRR).
	 *  - Program MTU-safe uniform 0x1000 (4096 B >= 1536 B) DWRR quantum
	 *    across all physical UNI/WAN queues Q0..Q63 (ports 0..7), while
	 *    preserving OEM 0x100 on Port 8 (Q64..71 = RED 384..391 CPU RX).
	 */
	writel((state->ssch_saved[0] & ~ZX279133_SSCH_FLAT_CFG_MASK) | 0x3002U,
	       base + ZX279133_SSCH_CFG);
	writel(0, base + ZX279133_SSCH_MODE0);
	writel(0, base + ZX279133_SSCH_MODE1);
	writel(0, base + ZX279133_SSCH_QUEUE_ENABLE0);
	writel(0, base + ZX279133_SSCH_QUEUE_ENABLE1);

	gate = readl(base + ZX279133_SCH_AUTO_GATE_REG);
	if (gate & ZX279133_SCH_AUTO_GATE_BIT)
		writel(gate & ~ZX279133_SCH_AUTO_GATE_BIT,
		       base + ZX279133_SCH_AUTO_GATE_REG);

	for (i = 0; i < ZX279133_SSCH_QUEUE_COUNT; i++) {
		u32 ssch_q_weight = (i < 64U) ? 0x1000U : 0x100U;

		ret = zx279133_ssch_ind_write_locked(base, 0, i, ssch_q_weight);
		if (ret)
			goto out_gate;
		ret = zx279133_ssch_ind_write_locked(base, 3, i, 0x1fffffffU);
		if (ret)
			goto out_gate;
		ret = zx279133_ssch_ind_write_locked(base, 4, i, 0x1fffffU);
		if (ret)
			goto out_gate;
	}
	for (i = 0; i < ZX279133_SSCH_PORT_COUNT; i++) {
		ret = zx279133_ssch_ind_write_locked(base, 1, i,
						     0x1fffffffU);
		if (ret)
			goto out_gate;
		ret = zx279133_ssch_ind_write_locked(base, 2, i,
						     0x1fffffU);
		if (ret)
			goto out_gate;
	}

out_gate:
	if (gate & ZX279133_SCH_AUTO_GATE_BIT) {
		u32 cur = readl(base + ZX279133_SCH_AUTO_GATE_REG);

		writel(cur | ZX279133_SCH_AUTO_GATE_BIT,
		       base + ZX279133_SCH_AUTO_GATE_REG);
	}
	if (ret)
		return ret;

	writel((state->ssch_saved[1] & ~ZX279133_SSCH_SPEND_BYTE_MASK) | 0x814U,
	       base + ZX279133_SSCH_SPEND_BYTE);
	writel((state->ssch_saved[2] & ~ZX279133_SSCH_FILL_TIME_MASK) | 0x400U,
	       base + ZX279133_SSCH_FILL_TIME);
	writel(250000000, base + ZX279133_SSCH_AGING_TIME);
	writel((state->ssch_saved[0] & ~ZX279133_SSCH_FLAT_CFG_MASK) |
	       0x3002U,
	       base + ZX279133_SSCH_CFG);
	return 0;
}

static void zx279133_ssch_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->ssch_prepared)
		return;

	for (i = 0; i < ARRAY_SIZE(zx279133_ssch_offsets); i++)
		writel(state->ssch_saved[i], base + zx279133_ssch_offsets[i]);
	state->ssch_prepared = false;
}

static const u32 zx279133_wsch_offsets[] = {
	ZX279133_WSCH_CFG,
	ZX279133_WSCH_SPEND_BYTE,
	ZX279133_WSCH_FILL_TIME,
	ZX279133_WSCH_NP1_FILL(0),
	ZX279133_WSCH_NP1_FILL(1),
	ZX279133_WSCH_NP1_FILL(2),
	ZX279133_WSCH_NP1_FILL(3),
	ZX279133_WSCH_NP1_FILL(4),
	ZX279133_WSCH_NP1_FILL(5),
	ZX279133_WSCH_NP1_MAX(0),
	ZX279133_WSCH_NP1_MAX(1),
	ZX279133_WSCH_NP1_MAX(2),
	ZX279133_WSCH_NP1_MAX(3),
	ZX279133_WSCH_NP1_MAX(4),
	ZX279133_WSCH_NP1_MAX(5),
};
/*
 * F7005MV3 np.ko wschRegTable (.data+0xaf50) + tm_wsch_initial (0xdaf34):
 * clear per-queue shaper gates [13:2], set woe/np1 spend_byte = 24 (0x1818),
 * fill_time = 0x400, and open all 6 NP1 loopback queue token buckets to max.
 */
static void zx279133_wsch_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i, q;

	/* WSCH (0x2c400..0x2c4a4) is a ZX279133-only scheduler block. */
	for (i = 0; i < ARRAY_SIZE(zx279133_wsch_offsets); i++)
		state->wsch_saved[i] = readl(base + zx279133_wsch_offsets[i]);

	for (q = 0; q < ZX279133_RED_NP1_QUEUE_COUNT; q++) {
		writel((state->wsch_saved[3 + q] & ~ZX279133_WSCH_NP1_FILL_MASK) |
		       ZX279133_WSCH_NP1_FILL_MASK,
		       base + ZX279133_WSCH_NP1_FILL(q));
		writel((state->wsch_saved[9 + q] & ~ZX279133_WSCH_NP1_MAX_MASK) |
		       ZX279133_WSCH_NP1_MAX_MASK,
		       base + ZX279133_WSCH_NP1_MAX(q));
	}
	writel((state->wsch_saved[1] & ~ZX279133_WSCH_SPEND_BYTE_MASK) |
	       ZX279133_WSCH_SPEND_BYTE_VALUE,
	       base + ZX279133_WSCH_SPEND_BYTE);
	writel((state->wsch_saved[2] & ~ZX279133_WSCH_FILL_TIME_MASK) | 0x400,
	       base + ZX279133_WSCH_FILL_TIME);
	writel((state->wsch_saved[0] & ~ZX279133_WSCH_QUEUE_SHARP_MASK) |
	       ZX279133_WSCH_SHARP_ENABLE,
	       base + ZX279133_WSCH_CFG);
	state->wsch_prepared = true;
}

static void zx279133_wsch_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	unsigned int i;

	if (!state->wsch_prepared)
		return;

	for (i = 1; i < ARRAY_SIZE(zx279133_wsch_offsets); i++)
		writel(state->wsch_saved[i], base + zx279133_wsch_offsets[i]);
	writel(state->wsch_saved[0], base + ZX279133_WSCH_CFG);
	state->wsch_prepared = false;
}

static void zx279133_woe_sch_prepare(void __iomem *base, struct zx279133_tm_core *state)
{
	state->woe_sch_saved[0] = readl(base + ZX279133_WOE_SCH_CFG);
	state->woe_sch_saved[1] = readl(base + ZX279133_WOE_SCH_FILL_TIME);

	writel(state->woe_sch_saved[0] | ZX279133_WOE_SCH_SHARP_ENABLE,
	       base + ZX279133_WOE_SCH_CFG);
	writel((state->woe_sch_saved[1] & ~ZX279133_WOE_SCH_FILL_TIME_MASK) |
	       0x400, base + ZX279133_WOE_SCH_FILL_TIME);
	state->woe_sch_prepared = true;
}

static void zx279133_woe_sch_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	if (!state->woe_sch_prepared)
		return;

	writel(state->woe_sch_saved[0], base + ZX279133_WOE_SCH_CFG);
	writel(state->woe_sch_saved[1], base + ZX279133_WOE_SCH_FILL_TIME);
	state->woe_sch_prepared = false;
}

int zx279133_tm_core_prepare(void __iomem *base, struct zx279133_tm_core *state,
			     const struct zx279133_dma_window *region)
{
	int ret;

	if (!region || !region->cpu || !region->publish || !region->phys ||
	    !IS_ALIGNED(region->phys, 4096) ||
	    region->size < ZX279133_BMU_ONU_REQUIRED_SIZE)
		return -EINVAL;
	if (region->phys > U32_MAX ||
	    ZX279133_BMU_ONU_REQUIRED_SIZE - 1 > U32_MAX - region->phys)
		return -ERANGE;

	ret = zx279133_np_reset_prepare(base, state);
	if (ret) {
		zx279133_np_reset_restore(base, state);
		return ret;
	}
	zx279133_greg_prepare(base, state);
	zx279133_dma_prepare(base, state);
	zx279133_bmu_prepare(base, state, region);
	ret = zx279133_qmg_prepare(base, state);
	if (ret)
		goto restore;
	zx279133_sopc_prepare(base, state);
	ret = zx279133_red_prepare(base, state);
	if (ret)
		goto restore;
	ret = zx279133_ssch_prepare(base, state);
	if (ret)
		goto restore;
	zx279133_wsch_prepare(base, state);
	zx279133_woe_sch_prepare(base, state);
	return 0;
restore:
	zx279133_tm_core_restore(base, state);
	return ret;
}

/* Caller restores downstream TM and quiesces DMA before restoring AXI. */
void zx279133_tm_core_restore(void __iomem *base, struct zx279133_tm_core *state)
{
	zx279133_woe_sch_restore(base, state);
	zx279133_wsch_restore(base, state);
	zx279133_ssch_restore(base, state);
	zx279133_red_restore(base, state);
	zx279133_sopc_restore(base, state);
	zx279133_qmg_restore(base, state);
	zx279133_bmu_restore(base, state);
	zx279133_dma_restore(base, state);
	zx279133_greg_restore(base, state);
	zx279133_np_reset_restore(base, state);
}
