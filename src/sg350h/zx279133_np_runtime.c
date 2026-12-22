// SPDX-License-Identifier: GPL-2.0-only
/* Shared packet-engine register initialization from ZWRT zx279133-np.c. */

#include <asm/io.h>
#include <linux/iopoll.h>
#include "zx279133.h"

#define ZX279133_BMU_SMCT_REF_COUNT	0x00002000
#define ZX279133_SIPC_CFG		0x4000
#define ZX279133_SIPC_SCH_MODE_SW	BIT(2)
#define ZX279133_SDET_FRAME_CFG		0x2040
#define ZX279133_SDET_DOWN_FRAME_CFG	0x2044
#define ZX279133_SDET_UP_MAX_LEN	2048
#define ZX279133_SDET_UP_MIN_LEN	12
#define ZX279133_SDET_DOWN_MAX_LEN	2048
#define ZX279133_SDET_DOWN_MIN_LEN	12
#define ZX279133_SDET_UP_MAX_SHIFT	14
#define ZX279133_SDET_DOWN_MAX_SHIFT	16
#define ZX279133_SMCT_SEL_CFG0		0xc000
#define ZX279133_SMCT_SEL_CFG1		0xc004
#define ZX279133_SMCT_CTRL		0xc008
#define ZX279133_SMCT_MC_TH		0xc038
#define ZX279133_SMCT_NP1_TH		0xc05c
#define ZX279133_SMCT_IDM_SSCH_TH	0xc060
#define ZX279133_SMCT_COS_TH0		0xc028
#define ZX279133_SMCT_INPORT_TH0	0xc03c
#define ZX279133_SMCT_SEL_CFG0_VALUE	0x1f00
#define ZX279133_SMCT_SEL_CFG1_VALUE	0x1fff
#define ZX279133_SMCT_CTRL_VALUE	0x9
#define ZX279133_SMCT_COS_TH_VALUE	0x1b00
#define ZX279133_SMCT_COS7_TH_VALUE	0x1d00
#define ZX279133_SMCT_COS_LAST_VALUE	0x1fff
#define ZX279133_SMCT_INPORT_TH_VALUE	0x1c00
#define ZX279133_SMCT_NP1_TH_VALUE	0x1a00
#define ZX279133_SMCT_MC_TH_VALUE	0x1c00
#define ZX279133_SMCT_MC_TH_MASK	GENMASK(13, 0)
#define ZX279133_SMCT_PAIR_PRESERVE_MASK	(GENMASK(31, 30) | GENMASK(15, 14))
#define ZX279133_SMCT_PAIR_HI_SHIFT	16
#define ZX279133_ISU_CFG		0x10000
#define ZX279133_ISU_INIT_REQ		0x10004
#define ZX279133_ISU_DWRR_WEIGHT	0x10040
#define ZX279133_ISU_RING_GAP		0x1010c
#define ZX279133_ODMA_ISU_SP_EN	0x14000
#define ZX279133_ISU_CFG_MASK		GENMASK(1, 0)
#define ZX279133_ISU_SPA_SP_EN		BIT(1)
#define ZX279133_ISU_INIT_REQ_MASK	GENMASK(2, 0)
#define ZX279133_ISU_INIT_REQ_VALUE	0x7
#define ZX279133_ISU_DWRR_WEIGHT_VALUE	0x01010202
#define ZX279133_ISU_RING_GAP_MASK	GENMASK(11, 0)
#define ZX279133_ISU_RING_GAP_VALUE	3
#define ZX279133_ODMA_ISU_SP_EN_BIT	BIT(0)
#define ZX279133_SPA_IPV6_CRC_MODE	0x8000
#define ZX279133_SPA_IPV6_CRC_BIT	BIT(31)
#define ZX279133_SPA_TCP_CTRL_MASK	GENMASK(19, 12)
#define ZX279133_SPA_TCP_CTRL_VALUE	0x7
#define ZX279133_GLB_OAM_EN		0x10
#define ZX279133_GLB_OAM_MASK		GENMASK(19, 14)
#define ZX279133_GLB_OAM_SG351_VALUE	0xf8000

static const u32 zx279133_smct_offsets[] = {
	ZX279133_SMCT_SEL_CFG0,
	ZX279133_SMCT_SEL_CFG1,
	ZX279133_SMCT_CTRL,
	ZX279133_SMCT_COS_TH0,
	ZX279133_SMCT_COS_TH0 + 0x4,
	ZX279133_SMCT_COS_TH0 + 0x8,
	ZX279133_SMCT_COS_TH0 + 0xc,
	ZX279133_SMCT_INPORT_TH0,
	ZX279133_SMCT_INPORT_TH0 + 0x4,
	ZX279133_SMCT_INPORT_TH0 + 0x8,
	ZX279133_SMCT_INPORT_TH0 + 0xc,
	ZX279133_SMCT_INPORT_TH0 + 0x10,
	ZX279133_SMCT_INPORT_TH0 + 0x14,
	ZX279133_SMCT_INPORT_TH0 + 0x18,
	ZX279133_SMCT_INPORT_TH0 + 0x1c,
	ZX279133_SMCT_MC_TH,
	ZX279133_SMCT_NP1_TH,
	ZX279133_SMCT_IDM_SSCH_TH,
};

static inline u32 zx279133_smct_scale_th(u32 base_th, u32 delta)
{
	if (delta >= base_th || base_th - delta < 0x100U)
		return 0x100U;
	return (base_th - delta) & ZX279133_SMCT_MC_TH_MASK;
}

/*
 * F7005MV3 np.ko smct_init (0xd3a4..0xd698):
 *  - On 8,192-buffer BMU pools (delta = 0), program exact OEM watermarks
 *    (0x1a00..0x1fff).
 *  - On smaller BMU pools (e.g. 6,144 buffers, delta = 0x800), shift all
 *    14-bit watermarks down by delta (0x1200..0x17ff) so tail-drop always
 *    fires strictly before exhausting the physical BMU pool.
 */
static void zx279133_smct_prepare(void __iomem *base, struct zx279133_np_runtime *state, u32 normal_count)
{
	u32 delta = (normal_count < ZX279133_BMU_SMCT_REF_COUNT) ?
		    (ZX279133_BMU_SMCT_REF_COUNT - normal_count) : 0;
	u32 sel_cfg0 = zx279133_smct_scale_th(ZX279133_SMCT_SEL_CFG0_VALUE,
					      delta);
	u32 sel_cfg1 = zx279133_smct_scale_th(ZX279133_SMCT_SEL_CFG1_VALUE,
					      delta);
	u32 cos_th = zx279133_smct_scale_th(ZX279133_SMCT_COS_TH_VALUE, delta);
	u32 cos7_th = zx279133_smct_scale_th(ZX279133_SMCT_COS7_TH_VALUE,
					     delta);
	u32 cos_last = zx279133_smct_scale_th(ZX279133_SMCT_COS_LAST_VALUE,
					      delta);
	u32 inport_th = zx279133_smct_scale_th(ZX279133_SMCT_INPORT_TH_VALUE,
					       delta);
	u32 mc_th = zx279133_smct_scale_th(ZX279133_SMCT_MC_TH_VALUE, delta);
	u32 np1_th = zx279133_smct_scale_th(ZX279133_SMCT_NP1_TH_VALUE, delta);
	u32 cos_pairs[4] = {
		cos_th | cos_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		cos_th | cos_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		cos_th | cos_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		cos_last | cos7_th << ZX279133_SMCT_PAIR_HI_SHIFT,
	};
	u32 inport_pairs[8] = {
		inport_th | inport_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		inport_th | inport_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		inport_th | inport_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		inport_th | inport_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		cos7_th | inport_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		inport_th | cos7_th << ZX279133_SMCT_PAIR_HI_SHIFT,
		cos_last | cos_last << ZX279133_SMCT_PAIR_HI_SHIFT,
		cos_last | inport_th << ZX279133_SMCT_PAIR_HI_SHIFT,
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(zx279133_smct_offsets); i++)
		state->smct_saved[i] = readl(base + zx279133_smct_offsets[i]);

	writel((state->smct_saved[0] & ~ZX279133_SMCT_MC_TH_MASK) | sel_cfg0,
	       base + ZX279133_SMCT_SEL_CFG0);
	writel((state->smct_saved[1] & ~ZX279133_SMCT_MC_TH_MASK) | sel_cfg1,
	       base + ZX279133_SMCT_SEL_CFG1);
	writel(ZX279133_SMCT_CTRL_VALUE, base + ZX279133_SMCT_CTRL);
	for (i = 0; i < ARRAY_SIZE(cos_pairs); i++)
		writel((state->smct_saved[3 + i] &
			ZX279133_SMCT_PAIR_PRESERVE_MASK) | cos_pairs[i],
		       base + ZX279133_SMCT_COS_TH0 + 4 * i);
	for (i = 0; i < ARRAY_SIZE(inport_pairs); i++)
		writel((state->smct_saved[7 + i] &
			ZX279133_SMCT_PAIR_PRESERVE_MASK) | inport_pairs[i],
		       base + ZX279133_SMCT_INPORT_TH0 + 4 * i);
	writel((state->smct_saved[15] & ~ZX279133_SMCT_MC_TH_MASK) | mc_th,
	       base + ZX279133_SMCT_MC_TH);
	writel((state->smct_saved[16] & ~ZX279133_SMCT_MC_TH_MASK) | np1_th,
	       base + ZX279133_SMCT_NP1_TH);
	writel((state->smct_saved[17] & ZX279133_SMCT_PAIR_PRESERVE_MASK) |
	       np1_th | np1_th << ZX279133_SMCT_PAIR_HI_SHIFT,
	       base + ZX279133_SMCT_IDM_SSCH_TH);
	state->smct_prepared = true;
}

static void zx279133_smct_restore(void __iomem *base, struct zx279133_np_runtime *state)
{
	unsigned int i;

	if (!state->smct_prepared)
		return;

	for (i = 0; i < ARRAY_SIZE(zx279133_smct_offsets); i++)
		writel(state->smct_saved[i], base + zx279133_smct_offsets[i]);
	state->smct_prepared = false;
}

static int zx279133_nppu_early_prepare(void __iomem *base, struct zx279133_np_runtime *state)
{
	u32 value;
	int ret;

	state->nppu_early_saved[0] = readl(base + ZX279133_ISU_CFG);
	state->nppu_early_saved[1] = readl(base + ZX279133_ISU_INIT_REQ);
	state->nppu_early_saved[2] = readl(base + ZX279133_ISU_DWRR_WEIGHT);
	state->nppu_early_saved[3] =
		readl(base + ZX279133_ISU_RING_GAP);
	state->nppu_early_saved[4] = readl(base + ZX279133_ODMA_ISU_SP_EN);

	ret = readl_poll_sleep_timeout(base + ZX279133_ISU_INIT_REQ,
					value,
					!(value & ZX279133_ISU_INIT_REQ_MASK),
					1, 1000);
	if (ret)
		return ret;
	writel((value & ~ZX279133_ISU_INIT_REQ_MASK) |
	       ZX279133_ISU_INIT_REQ_VALUE,
	       base + ZX279133_ISU_INIT_REQ);
	writel((state->nppu_early_saved[0] & ~ZX279133_ISU_CFG_MASK) |
	       ZX279133_ISU_SPA_SP_EN,
	       base + ZX279133_ISU_CFG);
	writel(ZX279133_ISU_DWRR_WEIGHT_VALUE,
	       base + ZX279133_ISU_DWRR_WEIGHT);
	writel((state->nppu_early_saved[3] & ~ZX279133_ISU_RING_GAP_MASK) |
	       ZX279133_ISU_RING_GAP_VALUE,
	       base + ZX279133_ISU_RING_GAP);
	writel(state->nppu_early_saved[4] | ZX279133_ODMA_ISU_SP_EN_BIT,
	       base + ZX279133_ODMA_ISU_SP_EN);
	state->nppu_early_prepared = true;

	ret = readl_poll_sleep_timeout(base + ZX279133_ISU_INIT_REQ,
					value,
					!(value & ZX279133_ISU_INIT_REQ_MASK),
					1, 1000);
	if (ret)
		return ret;

	return 0;
}

static void zx279133_nppu_early_restore(void __iomem *base, struct zx279133_np_runtime *state)
{
	if (!state->nppu_early_prepared)
		return;

	writel(state->nppu_early_saved[0], base + ZX279133_ISU_CFG);
	writel(state->nppu_early_saved[1] & ~ZX279133_ISU_INIT_REQ_MASK,
	       base + ZX279133_ISU_INIT_REQ);
	writel(state->nppu_early_saved[2], base + ZX279133_ISU_DWRR_WEIGHT);
	writel(state->nppu_early_saved[3],
	       base + ZX279133_ISU_RING_GAP);
	writel(state->nppu_early_saved[4], base + ZX279133_ODMA_ISU_SP_EN);
	state->nppu_early_prepared = false;
}

static void zx279133_nppu_late_prepare(void __iomem *base, struct zx279133_np_runtime *state)
{
	state->nppu_late_saved[0] = readl(base + ZX279133_SPA_IPV6_CRC_MODE);
	state->nppu_late_saved[1] = readl(base + ZX279133_GLB_OAM_EN);

	writel((state->nppu_late_saved[0] &
		~(ZX279133_SPA_IPV6_CRC_BIT | ZX279133_SPA_TCP_CTRL_MASK)) |
	       ZX279133_SPA_TCP_CTRL_VALUE << 12,
	       base + ZX279133_SPA_IPV6_CRC_MODE);
	writel((state->nppu_late_saved[1] & ~ZX279133_GLB_OAM_MASK) |
	       ZX279133_GLB_OAM_SG351_VALUE,
	       base + ZX279133_GLB_OAM_EN);
	state->nppu_late_prepared = true;
}

static void zx279133_nppu_late_restore(void __iomem *base, struct zx279133_np_runtime *state)
{
	if (!state->nppu_late_prepared)
		return;

	writel(state->nppu_late_saved[0], base + ZX279133_SPA_IPV6_CRC_MODE);
	writel(state->nppu_late_saved[1],
	       base + ZX279133_GLB_OAM_EN);
	state->nppu_late_prepared = false;
}

static void zx279133_sdet_prepare(void __iomem *base, struct zx279133_np_runtime *state)
{
	state->sdet_saved[0] = readl(base + ZX279133_SDET_FRAME_CFG);
	state->sdet_saved[1] = readl(base + ZX279133_SDET_DOWN_FRAME_CFG);

	writel((state->sdet_saved[0] & GENMASK(31, 28)) |
	       ZX279133_SDET_UP_MAX_LEN << ZX279133_SDET_UP_MAX_SHIFT |
	       ZX279133_SDET_UP_MIN_LEN,
	       base + ZX279133_SDET_FRAME_CFG);
	writel((state->sdet_saved[1] & GENMASK(31, 30)) |
	       ZX279133_SDET_DOWN_MAX_LEN << ZX279133_SDET_DOWN_MAX_SHIFT |
	       ZX279133_SDET_DOWN_MIN_LEN,
	       base + ZX279133_SDET_DOWN_FRAME_CFG);
	state->sdet_prepared = true;
}

static void zx279133_sdet_restore(void __iomem *base, struct zx279133_np_runtime *state)
{
	if (!state->sdet_prepared)
		return;

	writel(state->sdet_saved[0], base + ZX279133_SDET_FRAME_CFG);
	writel(state->sdet_saved[1], base + ZX279133_SDET_DOWN_FRAME_CFG);
	state->sdet_prepared = false;
}

int zx279133_np_runtime_prepare(void __iomem *base,
				struct zx279133_np_runtime *state, u32 bmu_count)
{
	int ret;

	if (!bmu_count)
		return -EINVAL;
	ret = zx279133_nppu_early_prepare(base, state);
	if (ret) {
		zx279133_nppu_early_restore(base, state);
		return ret;
	}
	zx279133_smct_prepare(base, state, bmu_count);
	zx279133_nppu_late_prepare(base, state);
	zx279133_sdet_prepare(base, state);
	state->sipc_saved = readl(base + ZX279133_SIPC_CFG);
	clrbits_le32(base + ZX279133_SIPC_CFG, ZX279133_SIPC_SCH_MODE_SW);
	state->sipc_prepared = true;
	return 0;
}

/* TM restores its own pre-initialization SIPC state after this stage. */
void zx279133_np_runtime_restore(void __iomem *base,
				 struct zx279133_np_runtime *state)
{
	if (state->sipc_prepared) {
		writel(state->sipc_saved, base + ZX279133_SIPC_CFG);
		state->sipc_prepared = false;
	}
	zx279133_sdet_restore(base, state);
	zx279133_nppu_late_restore(base, state);
	zx279133_smct_restore(base, state);
	zx279133_nppu_early_restore(base, state);
}
