// SPDX-License-Identifier: GPL-2.0-only
/* USCH cold initialization and non-PON UOPC mode from ZWRT. */

#include <asm/io.h>
#include <linux/errno.h>
#include <linux/iopoll.h>
#include "zx279132.h"

#define ZX279132_USCH_CFG		0x28000
#define ZX279132_USCH_AGING_TIME		0x28004
#define ZX279132_USCH_SW_AGE_CFG	0x28008
#define ZX279132_USCH_IND_CMD		0x28014
#define ZX279132_USCH_IND_DONE		0x28018
#define ZX279132_USCH_IND_DATA		0x2801c
#define ZX279132_USCH_SPEND_BYTE	0x28024
#define ZX279132_USCH_FILL_TIME		0x28028
#define ZX279132_USCH_PON_SHARP_FILL	0x28034
#define ZX279132_USCH_PON_SHARP_MAX	0x28038
#define ZX279132_USCH_QUESCH_MOUNT(t)	(0x28340 + 4 * (t))
#define ZX279132_USCH_PQ_SHARP_EN	BIT(0)
#define ZX279132_USCH_DWRR_EN		BIT(1)
#define ZX279132_USCH_QUEUE_AGE_EN	BIT(2)
#define ZX279132_USCH_QUEUE_AGE_MODE	BIT(3)
#define ZX279132_USCH_TCONT_SHARP_EN	BIT(4)
#define ZX279132_USCH_QUESCH_SHARP_EN	BIT(5)
#define ZX279132_USCH_SECSCH_DWRR_EN	BIT(6)
#define ZX279132_USCH_PON_SHARP_EN	BIT(7)
#define ZX279132_USCH_CFG_MASK		GENMASK(6, 0)
#define ZX279132_USCH_FLAT_CFG_MASK	(ZX279132_USCH_SECSCH_DWRR_EN | \
					 ZX279132_USCH_QUEUE_AGE_MODE | \
					 ZX279132_USCH_QUEUE_AGE_EN | \
					 ZX279132_USCH_DWRR_EN)
#define ZX279132_USCH_SW_AGE_MASK	GENMASK(9, 0)
#define ZX279132_USCH_IND_CMD_MASK	0xffc001ffU
#define ZX279132_USCH_IND_DONE_BIT	BIT(0)
#define ZX279132_USCH_SPEND_BYTE_MASK	GENMASK(5, 0)
#define ZX279132_USCH_FILL_TIME_MASK	GENMASK(17, 0)
#define ZX279132_USCH_SHARP_FILL_MASK	GENMASK(20, 0)
#define ZX279132_USCH_SHARP_MAX_MASK	GENMASK(21, 0)
#define ZX279132_USCH_TCONT_COUNT	40
#define ZX279132_USCH_PQ_SHARP_TCONTS	16
#define ZX279132_USCH_SECSCH_COUNT	160
#define ZX279132_USCH_QUESCH_SHARP_COUNT 36
#define ZX279132_SCH_AUTO_GATE_REG	0x00b8
#define ZX279132_SCH_AUTO_GATE_BIT	BIT(6)

#define ZX279132_UOPC_TCONT_CMD		0x30000
#define ZX279132_UOPC_BURST_NUM		0x3004c
#define ZX279132_UOPC_GAP_MODE		0x30064
#define ZX279132_UOPC_FIFO_DEPTH		0x30200
#define ZX279132_UOPC_FIFO_ENABLE0	0x30204
#define ZX279132_UOPC_FIFO_ENABLE1	0x30208
#define ZX279132_UOPC_FIFO_SELECT0	0x3020c
#define ZX279132_UOPC_FIFO_SELECT1	0x30210
#define ZX279132_UOPC_FIFO_BASE0		0x30218
#define ZX279132_UOPC_FIFO_BASE1		0x3021c
#define ZX279132_UOPC_FIFO_BASE2		0x30220
#define ZX279132_UOPC_FIFO_BASE3		0x30224
#define ZX279132_UOPC_FIFO_BASE4		0x30228
#define ZX279132_UOPC_INFO_AFULL_GAP	0x30240
#define ZX279132_UOPC_PRE_AFULL_GAP0	0x30254
#define ZX279132_UOPC_PRE_AFULL_GAP1	0x30258
#define ZX279132_UOPC_TCONT_CMD_BIT	BIT(3)
#define ZX279132_UOPC_TCONT_MODE_MASK	GENMASK(5, 3)
#define ZX279132_UOPC_HIGH8_MASK		GENMASK(31, 24)
#define ZX279132_UOPC_LOW8_MASK		GENMASK(7, 0)
#define ZX279132_UOPC_LOW2_MASK		GENMASK(1, 0)
#define ZX279132_UOPC_INFO_GAP_MASK	GENMASK(4, 0)
#define ZX279132_UOPC_PRE_GAP_MASK	0x0fff0fff
#define ZX279132_UOPC_LOW12_MASK		GENMASK(11, 0)

static const u32 zx279132_usch_offsets[] = {
	ZX279132_USCH_CFG,
	ZX279132_USCH_AGING_TIME,
	ZX279132_USCH_SPEND_BYTE,
	ZX279132_USCH_FILL_TIME,
	ZX279132_USCH_PON_SHARP_FILL,
	ZX279132_USCH_PON_SHARP_MAX,
	ZX279132_USCH_SW_AGE_CFG,
};

/*
 * OEM np.ko:usch_ind_write (0x5ec6c) + usch_set_indirect_rw_cmd (0x5e920):
 * command precedes data (poll 0x28018 BIT(0) -> write 0x28014 -> poll 0x28018
 * BIT(0) -> write 0x2801c), serialized under np_ind_lock with 0x00b8 BIT(6)
 * scheduler auto-gate cleared across the transaction.
 */
static int zx279132_usch_ind_write_locked(void __iomem *base, u8 ram,
					  u16 index, u32 val)
{
	u32 cmd, status;
	int ret;

	ret = readl_poll_sleep_timeout(base + ZX279132_USCH_IND_DONE,
					status,
					status & ZX279132_USCH_IND_DONE_BIT,
					1, 1000);
	if (ret)
		return ret;

	cmd = (readl(base + ZX279132_USCH_IND_CMD) &
	       ~ZX279132_USCH_IND_CMD_MASK) |
	      ((u32)(ram & 0xfU) << 22) | (index & 0x1ffU);
	writel(cmd, base + ZX279132_USCH_IND_CMD);

	ret = readl_poll_sleep_timeout(base + ZX279132_USCH_IND_DONE,
					status,
					status & ZX279132_USCH_IND_DONE_BIT,
					1, 1000);
	if (ret)
		return ret;

	writel(val, base + ZX279132_USCH_IND_DATA);
	return 0;
}

static int zx279132_usch_prepare(void __iomem *base, struct zx279132_lan_tm *eth)
{
	unsigned int i, tcont, q;
	u32 gate;
	int ret = 0;

	for (i = 0; i < ARRAY_SIZE(zx279132_usch_offsets); i++)
		eth->usch_saved[i] = readl(base + zx279132_usch_offsets[i]);
	for (tcont = 0; tcont < ZX279132_USCH_TCONT_COUNT; tcont++)
		eth->usch_mount_saved[tcont] =
			readl(base + ZX279132_USCH_QUESCH_MOUNT(tcont));
	eth->usch_prepared = true;

	/*
	 * SoC-level cold-start initialization across all boards (SR1010,
	 * SR1010 Max, and PON ONUs) without relying on U-Boot residuals:
	 *  1. Quiesce USCH_CFG (0x28000) and clear USCH_SW_AGE_CFG (0x28008).
	 *  2. Mount all 8 queues Q0..Q7 onto stage-2 secsch 0 (0x000000ff) at
	 *     0x28340 + 4*tcont for all 40 T-CONTs per OEM switch.ko:sw_qos_init
	 *     (0xb0e0..0xb1a4) + np.ko:usch_set_quesch_mount_tcont_que (0x5f4a8).
	 *  3. Initialize all 10 writable USCH indirect RAMs (RAM 0..3, 5..10)
	 *     and enable DWRR + secsch DWRR + non-drop aging (USCH_CFG = 0x4e,
	 *     all four pon/quesch/tcont/pq shaper bits [7,5,4,0] = 0).
	 */
	writel(eth->usch_saved[0] &
	       ~(ZX279132_USCH_PON_SHARP_EN | ZX279132_USCH_CFG_MASK),
	       base + ZX279132_USCH_CFG);
	writel(eth->usch_saved[6] & ~ZX279132_USCH_SW_AGE_MASK,
	       base + ZX279132_USCH_SW_AGE_CFG);
	for (tcont = 0; tcont < ZX279132_USCH_TCONT_COUNT; tcont++)
		writel(0x000000ffU,
		       base + ZX279132_USCH_QUESCH_MOUNT(tcont));

	gate = readl(base + ZX279132_SCH_AUTO_GATE_REG);
	if (gate & ZX279132_SCH_AUTO_GATE_BIT)
		writel(gate & ~ZX279132_SCH_AUTO_GATE_BIT,
		       base + ZX279132_SCH_AUTO_GATE_REG);

	for (tcont = 0; tcont < ZX279132_USCH_TCONT_COUNT; tcont++) {
		ret = zx279132_usch_ind_write_locked(base, 0, tcont, 0x00U);
		if (ret)
			goto out_gate;
		ret = zx279132_usch_ind_write_locked(base, 5, tcont, 0x1fffffU);
		if (ret)
			goto out_gate;
		ret = zx279132_usch_ind_write_locked(base, 6, tcont, 0x3fffffU);
		if (ret)
			goto out_gate;
		ret = zx279132_usch_ind_write_locked(base, 7, tcont, 0x00U);
		if (ret)
			goto out_gate;

		for (q = 0; q < 8; q++) {
			u16 qidx = tcont * 8 + q;
			u32 usch_q_weight = (tcont >= 1U) ? 0x1000U : 0x100U;

			ret = zx279132_usch_ind_write_locked(base, 1, qidx,
							     usch_q_weight);
			if (ret)
				goto out_gate;
			if (tcont < ZX279132_USCH_PQ_SHARP_TCONTS) {
				ret = zx279132_usch_ind_write_locked(
					base, 2, qidx, 0x1fffffU);
				if (ret)
					goto out_gate;
				ret = zx279132_usch_ind_write_locked(
					base, 3, qidx, 0x3fffffU);
				if (ret)
					goto out_gate;
			}
		}
	}

	for (i = 0; i < ZX279132_USCH_SECSCH_COUNT; i++) {
		ret = zx279132_usch_ind_write_locked(base, 8, i, 0x100U);
		if (ret)
			goto out_gate;
		if (i < ZX279132_USCH_QUESCH_SHARP_COUNT) {
			ret = zx279132_usch_ind_write_locked(base, 9, i,
							     0x1fffffU);
			if (ret)
				goto out_gate;
			ret = zx279132_usch_ind_write_locked(base, 10, i,
							     0x3fffffU);
			if (ret)
				goto out_gate;
		}
	}

out_gate:
	if (gate & ZX279132_SCH_AUTO_GATE_BIT) {
		u32 cur = readl(base + ZX279132_SCH_AUTO_GATE_REG);

		writel(cur | ZX279132_SCH_AUTO_GATE_BIT,
		       base + ZX279132_SCH_AUTO_GATE_REG);
	}
	if (ret)
		return ret;

	writel((eth->usch_saved[2] & ~ZX279132_USCH_SPEND_BYTE_MASK) | 20U,
	       base + ZX279132_USCH_SPEND_BYTE);
	writel((eth->usch_saved[3] & ~ZX279132_USCH_FILL_TIME_MASK) | 0x400U,
	       base + ZX279132_USCH_FILL_TIME);
	writel((eth->usch_saved[4] & ~ZX279132_USCH_SHARP_FILL_MASK) |
	       0x1fffffU, base + ZX279132_USCH_PON_SHARP_FILL);
	writel((eth->usch_saved[5] & ~ZX279132_USCH_SHARP_MAX_MASK) |
	       0x3fffffU, base + ZX279132_USCH_PON_SHARP_MAX);
	writel(250000000, base + ZX279132_USCH_AGING_TIME);
	writel((eth->usch_saved[0] &
		~(ZX279132_USCH_PON_SHARP_EN | ZX279132_USCH_CFG_MASK)) |
	       ZX279132_USCH_FLAT_CFG_MASK, base + ZX279132_USCH_CFG);
	return 0;
}

static void zx279132_usch_restore(void __iomem *base, struct zx279132_lan_tm *eth)
{
	unsigned int i;

	if (!eth->usch_prepared)
		return;

	for (i = 0; i < ZX279132_USCH_TCONT_COUNT; i++)
		writel(eth->usch_mount_saved[i],
		       base + ZX279132_USCH_QUESCH_MOUNT(i));
	for (i = 0; i < ARRAY_SIZE(zx279132_usch_offsets); i++)
		writel(eth->usch_saved[i], base + zx279132_usch_offsets[i]);
	eth->usch_prepared = false;
}

static int zx279132_usch_tcont0_reassert(void __iomem *base)
{
	u32 gate = readl(base + ZX279132_SCH_AUTO_GATE_REG);
	unsigned int q;
	int ret;

	if (gate & ZX279132_SCH_AUTO_GATE_BIT)
		clrbits_le32(base + ZX279132_SCH_AUTO_GATE_REG,
			     ZX279132_SCH_AUTO_GATE_BIT);
	ret = zx279132_usch_ind_write_locked(base, 0, 0, 0);
	if (!ret)
		ret = zx279132_usch_ind_write_locked(base, 5, 0, 0x1fffff);
	if (!ret)
		ret = zx279132_usch_ind_write_locked(base, 6, 0, 0x3fffff);
	for (q = 0; !ret && q < 8; q++) {
		ret = zx279132_usch_ind_write_locked(base, 1, q, 0x100);
		if (!ret)
			ret = zx279132_usch_ind_write_locked(base, 2, q, 0x1fffff);
		if (!ret)
			ret = zx279132_usch_ind_write_locked(base, 3, q, 0x3fffff);
	}
	if (gate & ZX279132_SCH_AUTO_GATE_BIT)
		setbits_le32(base + ZX279132_SCH_AUTO_GATE_REG,
			     ZX279132_SCH_AUTO_GATE_BIT);
	return ret;
}

static const u32 zx279132_uopc_offsets[] = {
	ZX279132_UOPC_BURST_NUM,
	ZX279132_UOPC_FIFO_DEPTH,
	ZX279132_UOPC_FIFO_ENABLE0,
	ZX279132_UOPC_FIFO_ENABLE1,
	ZX279132_UOPC_FIFO_SELECT0,
	ZX279132_UOPC_FIFO_SELECT1,
	ZX279132_UOPC_FIFO_BASE0,
	ZX279132_UOPC_FIFO_BASE1,
	ZX279132_UOPC_FIFO_BASE2,
	ZX279132_UOPC_FIFO_BASE3,
	ZX279132_UOPC_FIFO_BASE4,
	ZX279132_UOPC_INFO_AFULL_GAP,
	ZX279132_UOPC_PRE_AFULL_GAP0,
	ZX279132_UOPC_PRE_AFULL_GAP1,
	ZX279132_UOPC_GAP_MODE,
};

static int zx279132_uopc_set_tcont_mode(void __iomem *base)
{
	u32 value;
	int ret;

	ret = readl_poll_sleep_timeout(base + ZX279132_UOPC_TCONT_CMD,
					value,
					!(value & ZX279132_UOPC_TCONT_CMD_BIT),
					1, 1000);
	if (ret)
		return ret;

	/* OEM np.ko:uopc_set_tcont_mode(0) clears mode bits without pulsing BIT(3) */
	writel(value & ~ZX279132_UOPC_TCONT_MODE_MASK,
	       base + ZX279132_UOPC_TCONT_CMD);
	return 0;
}

static int zx279132_uopc_command(void __iomem *base)
{
	u32 value;
	int ret;

	ret = readl_poll_sleep_timeout(base + ZX279132_UOPC_TCONT_CMD,
					value,
					!(value & ZX279132_UOPC_TCONT_CMD_BIT),
					1, 1000);
	if (ret)
		return ret;

	writel(value | ZX279132_UOPC_TCONT_CMD_BIT,
	       base + ZX279132_UOPC_TCONT_CMD);

	ret = readl_poll_sleep_timeout(base + ZX279132_UOPC_TCONT_CMD,
					value,
					!(value & ZX279132_UOPC_TCONT_CMD_BIT),
					1, 1000);
	if (ret)
		return ret;

	return 0;
}

/*
 * Apply exact F7005MV3 np.ko:tm_uopc_initial (0xdb06c..0xdb4b4) 160-cell SRAM
 * allocation:
 *  - EPON / 10G-EPON WAN (modes 0/1/4): 8 FIFOs x 20 cells = 160,
 *    FIFO_SELECT0 = 0x0000a954.
 *  - GPON / XG-PON / XGS-PON WAN (modes 6/7/8) or Ethernet UNI WAN:
 *    17 FIFOs (8 + 8*10 + 8*9 = 160), FIFO_SELECT0 = 0xaaa95554.
 *  - PRE_AFULL_GAP0/1 (0x30254/258): OEM checks g_pon_work_mode & 0x500
 *    (10G US: 10G-EPON Sym mode 4 & XGS-PON mode 8) -> 0x00100010; all other
 *    modes (including 10G-EPON Asym mode 1 & 1G-EPON mode 0) -> 0x00110011.
 *  - UOPC_GAP_MODE (0x30064) is programmed BEFORE the single INIT_TCONT_REQ
 *    pulse, followed by UOPC_INFO_AFULL_GAP (0x30250) = 10.
 */
int zx279132_uopc_apply_no_wan(void __iomem *base,
			      struct zx279132_lan_tm *eth)
{
	int ret;

	if (!eth->usch_prepared || !eth->uopc_prepared)
		return -EINVAL;

	/* Native non-EPON layout reasserts open T-CONT 0 only. */
	ret = zx279132_usch_tcont0_reassert(base);
	if (ret)
		return ret;
	writel((eth->usch_saved[0] &
		~(ZX279132_USCH_PON_SHARP_EN | ZX279132_USCH_CFG_MASK)) |
	       ZX279132_USCH_FLAT_CFG_MASK, base + ZX279132_USCH_CFG);
	ret = zx279132_uopc_set_tcont_mode(base);
	if (ret)
		return ret;

	/* ZWRT uopc_apply_wan_mode(pon_wan=true): GAP_MODE BIT(0) set. */
	writel(eth->uopc_saved[14] | BIT(0),
	       base + ZX279132_UOPC_GAP_MODE);

	writel(0x06060606U, base + ZX279132_UOPC_BURST_NUM);
	writel(eth->uopc_saved[3] & ~ZX279132_UOPC_LOW8_MASK,
	       base + ZX279132_UOPC_FIFO_ENABLE1);

	writel(0x08090a08U, base + ZX279132_UOPC_FIFO_DEPTH);
	writel(0x0001ffffU, base + ZX279132_UOPC_FIFO_ENABLE0);
	writel(0xaaa95554U, base + ZX279132_UOPC_FIFO_SELECT0);
	writel((eth->uopc_saved[5] & ~ZX279132_UOPC_LOW2_MASK) | 2U,
	       base + ZX279132_UOPC_FIFO_SELECT1);
	writel(0x1c120800U, base + ZX279132_UOPC_FIFO_BASE0);
	writel(0x443a3026U, base + ZX279132_UOPC_FIFO_BASE1);
	writel(0x6a61584eU, base + ZX279132_UOPC_FIFO_BASE2);
	writel(0x8e857c73U, base + ZX279132_UOPC_FIFO_BASE3);
	writel((eth->uopc_saved[10] & ~ZX279132_UOPC_LOW8_MASK) | 0x97U,
	       base + ZX279132_UOPC_FIFO_BASE4);
	writel((eth->uopc_saved[12] & ~ZX279132_UOPC_PRE_GAP_MASK) |
	       0x00110011U, base + ZX279132_UOPC_PRE_AFULL_GAP0);
	writel((eth->uopc_saved[13] & ~ZX279132_UOPC_PRE_GAP_MASK) |
	       0x00110011U, base + ZX279132_UOPC_PRE_AFULL_GAP1);

	ret = zx279132_uopc_command(base);
	if (ret)
		return ret;

	writel((eth->uopc_saved[11] & ~ZX279132_UOPC_INFO_GAP_MASK) | 10U,
	       base + ZX279132_UOPC_INFO_AFULL_GAP);
	return 0;
}

static void zx279132_uopc_restore(void __iomem *base, struct zx279132_lan_tm *eth)
{
	unsigned int i;

	if (!eth->uopc_prepared)
		return;

	for (i = 0; i < ARRAY_SIZE(zx279132_uopc_offsets); i++)
		writel(eth->uopc_saved[i], base + zx279132_uopc_offsets[i]);
	eth->uopc_prepared = false;
}


int zx279132_lan_tm_prepare(void __iomem *base, struct zx279132_lan_tm *state)
{
	unsigned int i;
	int ret;

	ret = zx279132_usch_prepare(base, state);
	if (ret)
		goto restore;
	for (i = 0; i < ARRAY_SIZE(zx279132_uopc_offsets); i++)
		state->uopc_saved[i] = readl(base + zx279132_uopc_offsets[i]);
	state->uopc_prepared = true;
	ret = zx279132_uopc_apply_no_wan(base, state);
	if (!ret)
		return 0;
restore:
	zx279132_lan_tm_restore(base, state);
	return ret;
}

/* Caller must stop admission and quiesce DMA before restoring TM. */
void zx279132_lan_tm_restore(void __iomem *base, struct zx279132_lan_tm *state)
{
	zx279132_uopc_restore(base, state);
	zx279132_usch_restore(base, state);
}
