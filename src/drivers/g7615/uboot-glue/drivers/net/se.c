// SPDX-License-Identifier: GPL-2.0-only
/* Native ZX279132 SE table initialization from ZWRT zx279132-np.c. */

#include <asm/io.h>
#include <linux/iopoll.h>
#include <linux/string.h>
#include "zx279132.h"

#define ZX279132_PPU_AGCLK_CFG		0x1c
#define ZX279132_SMMU0_CMD_WRITE	0x8c000000
#define ZX279132_SE_PARSER_G988_CFG	0x400cc
#define ZX279132_SE_STAT_RUNTIME_CFG	0x58520
#define ZX279132_SE_STAT_RUNTIME_MASK	GENMASK(7, 0)

struct se_init {
	void __iomem *pps;
	u32 se_multi_idx_map;
	u32 se_hash_id_map[4];
	bool se_age_done;
};

static const u32 zx279132_core_sdt_info[][4] = {
	{ 0x0,  1, 0x3, 0x1000 },  { 0x1,  1, 0x3, 0x1 },
	{ 0x37, 1, 0x3, 0x1 },     { 0x2,  1, 0x3, 0x20 },
	{ 0x14, 1, 0x3, 0x20 },    { 0x15, 1, 0x3, 0x20 },
	{ 0x19, 1, 0x2, 0x20 },    { 0x40, 1, 0x3, 0x20 },
	{ 0x41, 1, 0x3, 0x20 },    { 0x42, 1, 0x3, 0x20 },
	{ 0x2e, 5, 0x3, 0x100 },   { 0x2f, 5, 0x3, 0x100 },
	{ 0x32, 1, 0x3, 0x40 },    { 0x3,  1, 0x1, 0x4000 },
	{ 0x4,  1, 0x7, 0x2000 },  { 0x8,  1, 0x0, 0x10000 },
	{ 0x16, 1, 0x3, 0x20 },    { 0x18, 1, 0x3, 0x20 },
	{ 0xf,  1, 0x3, 0x20 },    { 0x10, 1, 0x3, 0x20 },
	{ 0x11, 1, 0x3, 0x20 },    { 0x27, 1, 0x6, 0x400 },
	{ 0x6,  1, 0x3, 0x40 },    { 0x28, 1, 0x2, 0x40 },
	{ 0x29, 1, 0x3, 0x20 },    { 0x2a, 1, 0x3, 0x20 },
	{ 0x2c, 1, 0x3, 0x1000 },  { 0x44, 1, 0x3, 0x20 },
	{ 0x45, 1, 0x3, 0x20 },    { 0x46, 1, 0x3, 0x20 },
	{ 0x9,  3, 0x8, 0x64 },    { 0xa,  3, 0xa, 0x94 },
	{ 0xb,  3, 0x22, 0xd4 },   { 0xd,  3, 0x30, 0xd8 },
	{ 0xe,  3, 0x10, 0xed },   { 0x2b, 3, 0x10, 0xb8 },
	{ 0x43, 3, 0x30, 0xd8 },   { 0x2d, 3, 0x2, 0x40 },
	{ 0x1e, 3, 0x6, 0x1000054 }, { 0x33, 3, 0x6, 0x54 },
	{ 0x21, 3, 0x4, 0x44 },    { 0x24, 3, 0x4, 0x40 },
	{ 0xc,  3, 0x8, 0x45 },    { 0x13, 3, 0x4, 0x41 },
	{ 0x1a, 4, 0x1, 0x60000000 }, { 0x1b, 4, 0xc0, 0x40000000 },
	{ 0x1c, 4, 0x40, 0x40000000 }, { 0x1d, 4, 2048U, 0x40000000 },
	{ 0x38, 4, 0x80, 0x40000000 }, { 0x3b, 4, 0x40, 0x40000000 },
	{ 0x3c, 4, 0x40, 0x40000000 }, { 0x3d, 4, 0x40, 0x40000000 },
	{ 0x3e, 4, 0x800, 0x40000000 }, { 0x3f, 4, 0x800, 0x40000000 },
	{ 0x1f, 4, 0xc, 0x20000000 }, { 0x20, 4, 0x2, 0x40000000 },
	{ 0x22, 4, 0x88, 0x20000000 }, { 0x23, 4, 0x22, 0x40000000 },
	{ 0x25, 4, 0x20, 0x40000000 }, { 0x26, 4, 0x10, 0x20000000 },
	{ 0x12, 4, 0x8, 0x20000000 }, { 0x31, 4, 0x8, 0x20000000 },
	{ 0x64, 1, 0x2, 0x1 },     { 0x65, 1, 0x3, 0x21 },
	{ 0x66, 1, 0x1, 0x40 },    { 0x67, 1, 0x2, 0x4b0 },
	{ 0x68, 1, 0x1, 0x40 },
	{ 0x6e, 3, 0x6, 0x88 },    { 0x6b, 3, 0x4, 0x45 },
	{ 0x6f, 3, 0x4, 0x44 },
	{ 0x69, 4, 0xa0, 0x40000000 },
	{ 0x34, 1, 0x7, 0x8 },
};

static const u32 zx279132_se_sdt_bit_len[8] = {
	1, 32, 64, 128, 2, 4, 8, 16
};

static int zx279132_se_sdt_eram_write(struct se_init *eth, u32 sdt_no,
				      u32 depth, u32 base, u32 mode)
{
	u32 node[2];

	node[0] = depth << 2;
	node[1] = (16 * (base & 0xffff)) |
		  ((0x10 | (mode << 1)) << 24);

	return zx279132_smmu0_write(eth->pps, sdt_no, node, 2, 0xa8000000);
}

static int zx279132_se_parser_write(struct se_init *eth, u32 cmd,
				    const u32 *data, u32 words)
{
	u32 agclk = (readl(eth->pps + ZX279132_PPU_AGCLK_CFG) >> 1) & 1;
	u32 type = (cmd >> 9) & 7;
	u32 status, reg;
	int ret, i;

	if (agclk)
		writel(readl(eth->pps + ZX279132_PPU_AGCLK_CFG) & ~BIT(1),
		       eth->pps + ZX279132_PPU_AGCLK_CFG);

	ret = readl_poll_sleep_timeout(eth->pps + 0x40000, status,
					status & BIT(type), 1, 1000);
	if (!ret) {
		for (i = 0; i < words; i++)
			writel(data[i], eth->pps + 0x40040 + 4 * i);
		reg = readl(eth->pps + 0x40004);
		writel((cmd & 0xffff) | (reg & ~0xffff),
		       eth->pps + 0x40004);
	}

	if (agclk)
		writel(readl(eth->pps + ZX279132_PPU_AGCLK_CFG) | BIT(1),
		       eth->pps + ZX279132_PPU_AGCLK_CFG);

	return ret;
}

static int zx279132_se_parser_sdt_write(struct se_init *eth,
				 u32 sdt_no, const u32 *node)
{
	return zx279132_se_parser_write(eth, sdt_no | 0x8000, node, 2);
}

static int zx279132_se_stat_sdt_write(struct se_init *eth, u32 sdt_no,
				      const u32 *node)
{
	u32 agclk = (readl(eth->pps + ZX279132_PPU_AGCLK_CFG) >> 2) & 1;
	u32 reg;
	int ret = 0;

	if (agclk)
		writel(readl(eth->pps + ZX279132_PPU_AGCLK_CFG) & ~BIT(2),
		       eth->pps + ZX279132_PPU_AGCLK_CFG);

	writel(node[0], eth->pps + 0x58808);
	writel(node[1], eth->pps + 0x5880c);
	writel((sdt_no & 0xff) | 0x300, eth->pps + 0x58804);
	ret = readl_poll_sleep_timeout(eth->pps + 0x58818, reg, reg != 0,
					1, 1000);

	if (agclk)
		writel(readl(eth->pps + ZX279132_PPU_AGCLK_CFG) | BIT(2),
		       eth->pps + ZX279132_PPU_AGCLK_CFG);

	return ret;
}

static int zx279132_se_hash_sdt_create(struct se_init *eth, u32 sdt_no,
				       u32 key_len, u32 tf)
{
	static const u32 key_base_tab[4] = { 4, 1, 2, 4 };
	u32 low = tf & 0xff;
	u32 width = (low >> 6) & 3;
	u32 as_rsp = (low >> 2) & 3;
	u32 multi = (tf >> 4) & 1;
	u32 age = (tf >> 5) & 1;
	u32 node[2], data = 0;
	u32 t, field;
	int ret, i;

	if (multi) {
		t = __builtin_ffs(~eth->se_multi_idx_map) - 1;
		if (t >= 32)
			return -ENOSPC;
		eth->se_multi_idx_map |= BIT(t);
		t <<= 4;
		field = (t >> 5) & 0xf;
	} else {
		u32 key_base = key_base_tab[width];

		if (!key_len || ((key_base - 1) & key_len))
			return -EINVAL;
		t = __builtin_ffs(~eth->se_hash_id_map[width]) - 1;
		if (t >= 32)
			return -ENOSPC;
		eth->se_hash_id_map[width] |= BIT(t);
		field = (key_len / key_base) & 0xf;
	}

	if (age && !eth->se_age_done) {
		/*
		 * se_hash_creat_age_sdt: one 1-bit x (0x1000<<7) age table
		 * at age pool block 0 (262144 bits); 32 parser base-address writes,
		 * each with the age base (0).
		 */
		for (i = 0; i < 32; i++) {
			ret = zx279132_se_parser_write(eth, i | 0x8400,
						       &data, 1);
			if (ret)
				return ret;
		}
		eth->se_age_done = true;
	}

	node[0] = ((age << 3) | (multi << 2) | (((tf >> 24) & 1) << 4)) << 8;
	node[1] = 0x30000000 |
		  (((field << 3) | ((t >> 2) & 7)) << 16) |
		  ((width & 3) << 23) | ((tf & 1) << 25) |
		  (((as_rsp << 4) | ((t & 3) << 6)) << 8);

	ret = zx279132_se_parser_write(eth, sdt_no | 0x8000, node, 2);
	if (ret)
		return ret;


	/* hash_multi_index_info_hw_set_default(): zero the HW index info. */
	if (multi)
		return zx279132_se_parser_write(eth, t | 0x8600, &data, 1);

	return 0;
}

static int zx279132_se_fast_multi_prepare(struct se_init *eth)
{
	u32 config[] = {
		0xff000000, 0xffffffff, 0xffffffff, 0xffffffff,
		0, 0, 0, 0, 0, 0, 0, 0,
		0x01000344,
	};
	u32 index = 0x8000;
	int ret;

	/* SDT 43 starts at multi-hash index 48.  Config table 0 extracts the
	 * 16-byte IPv4 fast-flow key and selects 256-bit hash table ID 1.
	 */
	/* Linux key bytes 0..1 carry VID, as verified by R16 captures.
	 * Other parser/key layouts remain unchanged; VID0 is the legacy key.
	 */
	ret = zx279132_se_parser_write(eth, 0x8800, config,
				       ARRAY_SIZE(config));
	if (ret)
		return ret;

	return zx279132_se_parser_write(eth, 0x8630, &index, 1);
}

static int zx279132_se_sdt_create(struct se_init *eth)
{
	u32 eram_base = ZX279132_SMMU0_ERAM_START_BLOCK;
	u32 stat_base = 9 << 12;
	u32 depth, base, bit_len;
	u32 node[2];
	unsigned int i;
	int ret;

	/* se_age_manage_init: parser age table depth register. */
	writel(2047, eth->pps + 0x400c4);

	for (i = 0; i < ARRAY_SIZE(zx279132_core_sdt_info); i++) {
		u32 sdt_no = zx279132_core_sdt_info[i][0];
		u32 type = zx279132_core_sdt_info[i][1];
		u32 a = zx279132_core_sdt_info[i][2];
		u32 b = zx279132_core_sdt_info[i][3];

		if (sdt_no == 0x34)
			continue;

		switch (type) {
		case 1:
		case 5:
			bit_len = zx279132_se_sdt_bit_len[a & 7];
			depth = (bit_len * b + 127) >> 7;
			base = zx279132_smmu0_eram_alloc(&eram_base, depth);
			ret = zx279132_se_sdt_eram_write(eth, sdt_no, depth,
							 base, a);
			if (ret)
				return ret;
			if (type == 5) {
				node[0] = depth << 2;
				node[1] = (16 * (base & 0xffff)) |
					  ((0x10 | (a << 1)) << 24);
				ret = zx279132_se_parser_sdt_write(eth, sdt_no,
								   node);
				if (ret)
					return ret;
			}
			break;
		case 3:
			ret = zx279132_se_hash_sdt_create(eth, sdt_no, a, b);
			if (ret)
				return ret;
			break;
		case 4: {
			u32 st_mode = (b >> 24) >> 5;

			bit_len = zx279132_se_sdt_bit_len[st_mode];
			depth = (bit_len * a + 127) >> 7;
			base = stat_base;
			stat_base += depth;
			node[0] = depth << 12;
			node[1] = (base & 0xfffff) |
				  ((0x40 | (st_mode << 1)) << 24);
			ret = zx279132_se_stat_sdt_write(eth, sdt_no, node);
			if (ret)
				return ret;
			break;
		}
		default:
			break;
		}
	}

	ret = zx279132_se_fast_multi_prepare(eth);
	if (ret)
		return ret;

	/*
	 * The factory's runtime SE table contents captured live: sdt 6 (the
	 * 64-entry port table) and sdt 0x10 entry 4. The patterns below are
	 * the app's P2P-mode values; the microcode reads these directly.
	 */
	{
		static const struct {
			u32 blk, w0, w1, w2, w3;
		} tabs[] = {
			{ 22898 + 4, 0x54145414, 0x58185414, 0x581a4014, 0x581a581a },
			{ 23026 + 1, 0xffff0140, 0x7801ffff, 0, 0 },
			{ 23026 + 2, 0xffff0140, 0x7801ffff, 0, 0 },
			{ 23026 + 3, 0xffff0140, 0x7801ffff, 0, 0 },
			{ 23026 + 4, 0xffff0140, 0x7801ffff, 0, 0 },
			{ 23026 + 5, 0xffff0140, 0x7801ffff, 0, 0 },
			{ 23026 + 6, 0x00000040, 0, 0, 0 },
			{ 23026 + 7, 0xffff0140, 0x7801ffff, 0, 0 },
			{ 23026 + 8, 0, 0, 0, 0x80000000 },
		};
		u32 pt_base = zx279132_eram_post_qmg_block(23026U);
		u32 idx;

		for (idx = 0; idx < ARRAY_SIZE(tabs); idx++) {
			u32 node[4] = { tabs[idx].w0, tabs[idx].w1,
					tabs[idx].w2, tabs[idx].w3 };
			u32 blk = zx279132_eram_post_qmg_block(tabs[idx].blk);

			ret = zx279132_smmu0_write(eth->pps, blk << 7,
						   node, 4,
						   ZX279132_SMMU0_CMD_WRITE);
			if (ret)
				return ret;
		}
		for (idx = 0; idx < 16; idx++) {
			u32 node[4] = { 0x10000U << idx, 0, 0, 0 };

			ret = zx279132_smmu0_write(eth->pps,
						   (pt_base + 16 + idx) << 7,
						   node, 4,
						   ZX279132_SMMU0_CMD_WRITE);
			if (ret)
				return ret;
		}
		for (idx = 0; idx < 16; idx++) {
			u32 node[4] = { 0, 1U << idx, 0, 0 };

			ret = zx279132_smmu0_write(eth->pps,
						   (pt_base + 32 + idx) << 7,
						   node, 4,
						   ZX279132_SMMU0_CMD_WRITE);
			if (ret)
				return ret;
		}
	}

	return 0;
}

void zx279132_se_stat_runtime_prepare(void __iomem *pps)
{
	u32 agclk = readl(pps + ZX279132_PPU_AGCLK_CFG);
	u32 value;

	/* stat_init()'s isCpuType_133() path enables every stat RAM client. */
	if (agclk & BIT(2))
		writel(agclk & ~BIT(2),
		       pps + ZX279132_PPU_AGCLK_CFG);

	value = readl(pps + ZX279132_SE_STAT_RUNTIME_CFG);
	writel(value | ZX279132_SE_STAT_RUNTIME_MASK,
	       pps + ZX279132_SE_STAT_RUNTIME_CFG);

	if (agclk & BIT(2))
		writel(agclk, pps + ZX279132_PPU_AGCLK_CFG);

	/* G988 cfg BIT(1) is ZX279133-only. */
}

int zx279132_se_tables_prepare(void __iomem *pps)
{
	struct se_init state = { .pps = pps };

	return zx279132_se_sdt_create(&state);
}

#define SE_PARSER_RAM_DONE	0x40008
#define SE_PARSER_DEBUG_CFG	0x400c0
#define SE_SMMU0_RAM_DONE	0x48084
#define SE_SMMU1_HASH_BASE	0x44000
#define SE_HASH_CRC		0x500c8
#define SE_HASH_BULK		0x50208
#define SE_HASH_DEPTH0		0x50280
#define SE_HASH_DEPTH1		0x50284
#define SE_HASH_SIZE		0x01000000U

int zx279132_se_frontend_prepare(void __iomem *pps,
				 struct zx279132_se_frontend *state,
				 const struct zx279132_dma_window *hash)
{
	u32 status;
	unsigned int i;
	int ret;

	if (!hash || !hash->cpu || !hash->publish || !hash->phys ||
	    (hash->phys & 0xfff) || hash->size < SE_HASH_SIZE)
		return -EINVAL;
	if (hash->phys > U32_MAX || SE_HASH_SIZE - 1 > U32_MAX - hash->phys)
		return -ERANGE;
	if (state->prepared)
		return -EBUSY;

	ret = readl_poll_sleep_timeout(pps + SE_PARSER_RAM_DONE, status,
				     (status & GENMASK(4, 0)) == GENMASK(4, 0),
				     1, 1000);
	if (ret)
		return ret;
	ret = readl_poll_sleep_timeout(pps + SE_SMMU0_RAM_DONE, status,
				     status & BIT(0), 1, 1000);
	if (ret)
		return ret;

	state->parser_debug = readl(pps + SE_PARSER_DEBUG_CFG);
	writel((state->parser_debug & ~GENMASK(1, 0)) | 1,
	       pps + SE_PARSER_DEBUG_CFG);
	for (i = 0; i < ARRAY_SIZE(state->hash_base); i++)
		state->hash_base[i] = readl(pps + SE_SMMU1_HASH_BASE + 4 * i);
	state->crc = readl(pps + SE_HASH_CRC);
	state->bulk = readl(pps + SE_HASH_BULK);
	state->depth[0] = readl(pps + SE_HASH_DEPTH0);
	state->depth[1] = readl(pps + SE_HASH_DEPTH1);

	memset(hash->cpu, 0, SE_HASH_SIZE);
	hash->publish(hash->cpu, SE_HASH_SIZE);
	wmb();
	for (i = 0; i < ARRAY_SIZE(state->hash_base); i++)
		writel(i ? 0 : hash->phys >> 12, pps + SE_SMMU1_HASH_BASE + 4 * i);
	writel(state->crc & ~GENMASK(15, 0), pps + SE_HASH_CRC);
	writel((state->bulk & ~GENMASK(8, 1)) | BIT(1), pps + SE_HASH_BULK);
	writel(18, pps + SE_HASH_DEPTH0);
	writel(0, pps + SE_HASH_DEPTH1);
	state->prepared = true;
	return 0;
}

/* Restore after the packet engine has stopped using the hash window. */
void zx279132_se_frontend_restore(void __iomem *pps,
				 struct zx279132_se_frontend *state)
{
	unsigned int i;

	if (!state->prepared)
		return;
	for (i = 0; i < ARRAY_SIZE(state->hash_base); i++)
		writel(state->hash_base[i], pps + SE_SMMU1_HASH_BASE + 4 * i);
	writel(state->crc, pps + SE_HASH_CRC);
	writel(state->bulk, pps + SE_HASH_BULK);
	writel(state->depth[0], pps + SE_HASH_DEPTH0);
	writel(state->depth[1], pps + SE_HASH_DEPTH1);
	writel(state->parser_debug, pps + SE_PARSER_DEBUG_CFG);
	state->prepared = false;
}

#define SE_DDR_SIZE		0x02000000U
#define SE_DDR_SDT36_OFFSET	0x01400000U
#define SE_DDR_DIR_DEPTH	0x44020
#define SE_DDR_DIR_MASK		GENMASK(27, 0)

static void se_ddr_set_depth(void __iomem *pps, u32 depth)
{
	u32 gate = readl(pps + ZX279132_PPU_AGCLK_CFG);

	if (gate & 7)
		writel(gate & ~7U, pps + ZX279132_PPU_AGCLK_CFG);
	writel(depth, pps + SE_DDR_DIR_DEPTH);
	if (gate & 7)
		writel(gate, pps + ZX279132_PPU_AGCLK_CFG);
}

int zx279132_seddr_prepare(void __iomem *pps, struct zx279132_seddr *state,
			  const struct zx279132_dma_window *window)
{
	struct se_init init = { .pps = pps };
	u32 node[2];
	int ret;

	if (!window || !window->cpu || !window->publish || !window->phys ||
	    (window->phys & 0xfff) || window->size < SE_DDR_SIZE)
		return -EINVAL;
	if (window->phys > U32_MAX || SE_DDR_SIZE - 1 > U32_MAX - window->phys)
		return -ERANGE;
	if (state->prepared)
		return -EBUSY;

	/* No Linux telemetry header is needed for the hardware table. */
	memset(window->cpu, 0, SE_DDR_SIZE);
	window->publish(window->cpu, SE_DDR_SIZE);
	wmb();

	state->depth = readl(pps + SE_DDR_DIR_DEPTH);
	se_ddr_set_depth(pps, (state->depth & ~SE_DDR_DIR_MASK) |
			 (SE_DDR_SIZE >> 4));
	state->prepared = true;

	/* Type 2 (external linear DDR), bit 5 selects a 32-byte row. */
	node[0] = 0;
	node[1] = 0x20000000U | ((u32)((window->phys + SE_DDR_SDT36_OFFSET) >> 12) << 8) |
		  BIT(5);
	ret = zx279132_se_parser_sdt_write(&init, 0x36, node);
	if (ret)
		zx279132_seddr_restore(pps, state);
	return ret;
}

/* Run after blocking packet admission and quiescing the engine. */
void zx279132_seddr_restore(void __iomem *pps, struct zx279132_seddr *state)
{
	if (!state->prepared)
		return;
	se_ddr_set_depth(pps, state->depth);
	state->prepared = false;
}
