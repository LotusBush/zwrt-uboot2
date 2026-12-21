// SPDX-License-Identifier: GPL-2.0-only
/*
 * ZTE ZX279132 (G7615) Ethernet driver for U-Boot.
 *
 * Clean port of the immortalwrt-wen ZX279132 driver: native 62-instruction
 * PPU program, native IDM TX/RX ring + normal/jumbo buffer pools, and direct
 * CPU TX/RX without the ZWRT mcode/route framework.
 */

#include <asm/cache.h>
#include <asm/io.h>
#include <asm/unaligned.h>
#include <command.h>
#include <console.h>
#include <dm.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/if_ether.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <miiphy.h>
#include <net.h>
#include <phy.h>
#include <mapmem.h>
#include <time.h>
#include <configs/g7615-nppt.h>

#define ZX_NR_PORTS		4
#define ZX_MAX_NP_PORTS		64

/* IDM / BP geometry (matches immortalwrt-wen zx279132_eth.h) */
#define ZX_BP_RING_DEPTH	4096U
#define ZX_BP_NORM_CNT		3840U
#define ZX_BP_JUMBO_CNT		128U
#define ZX_BP_NORM_STRIDE	0x0900U
#define ZX_BP_JUMBO_STRIDE	0x3f00U
#define ZX_RX_HEADROOM		0x40U
#define ZX_BP_NORM_MAX_LEN	(ZX_BP_NORM_STRIDE - ZX_RX_HEADROOM)
#define ZX_TX_QUEUES		4U
#define ZX_RX_QUEUES		24U
#define ZX_RING_DESC_DEPTH	1024U

/* NPPT offsets */
#define NPPT_GREG_INIT_STAT	0x0080U
#define NPPT_SIPC_CTRL		0x04000U
#define NPPT_SPA_CTRL		0x08054U
#define NPPT_SPA_STAT		0x08058U
#define NPPT_SPA_DATA		0x0805cU
#define NPPT_SPA_LOCAL_MAC_LO	0x08300U
#define NPPT_SPA_LOCAL_MAC_HI	0x08304U
#define NPPT_TM_RED_CMD		0x20014U
#define NPPT_TM_RED_STAT	0x20018U
#define NPPT_TM_RED_D0		0x2001cU
#define NPPT_TM_RED_D1		0x20020U
#define NPPT_TM_RED_D2		0x20024U
#define NPPT_TM_RED_D3		0x20028U
#define NPPT_QMG_CTRL		0x24000U
#define NPPT_QMG_STAT		0x24004U
#define NPPT_SOPC_HALF_MODE	0x343f0U
#define NPPT_SMAC_BASE(m)	(0x40000U * ((m) + 1U))
#define NPPT_IDM_BASE		0x280000U
#define NPPT_RST_CTRL		0x2c0004U
#define NPPT_RST_IDM		BIT(29)

/* IDM registers (relative to nppt + NPPT_IDM_BASE) */
#define IDM_CTRL		0x000U
#define IDM_TX_RING_PA		0x004U
#define IDM_RX_RING_PA		0x008U
#define IDM_RING_CFG		0x00cU
#define IDM_INT_STAT		0x03cU
#define IDM_INT_MASK		0x040U
#define IDM_INT_ROUTE_CPU	0x044U
#define IDM_CPU_TX_DOORBELL	0x080U
#define IDM_CPU_TX_DONE		0x084U
#define IDM_CPU_RX_ACK		0x088U
#define IDM_RX_CNT_BASE		0x0c4U
#define IDM_BP_ADD		0x100U
#define IDM_NORM_BP_RING_PA	0x104U
#define IDM_JUMBO_BP_RING_PA	0x108U
#define IDM_NORM_BP_FREE	0x120U
#define IDM_RX_HEADROOM		0x124U
#define IDM_JUMBO_BP_FREE	0x12cU
#define IDM_CPU_IRQ_MASK	0x00ffffffU

struct zx_imw_tx_desc {
	__le32 buf_pa;		/* +0 */
	__le16 len_type;	/* +4: (len & 0x3fff) << 1 */
	u8 offset;		/* +6 */
	u8 inport_flags;	/* +7: 0x0f */
	u8 omci_l3;		/* +8 */
	u8 l4_offset;		/* +9 */
	u8 outport_ctrl;	/* +10: 0x40 | np_port */
	u8 rsvd0[9];		/* +11..19 */
	__le32 omci_ctrl;	/* +20 */
	__le16 pon_gem_id;	/* +24 */
	__le16 pon_tcont_qid;	/* +26 */
	u8 rsvd1[4];		/* +28..31 */
} __packed;

struct zx_imw_rx_desc {
	__le32 buf_pa;		/* +0 */
	__le16 len_flags;	/* +4: len[13:0], jumbo BIT14, OMCI BIT15 */
	u8 sport_flags;		/* +6: source port[5:0] */
	u8 out_flags;		/* +7 */
	u8 extra[24];		/* +8..31 */
} __packed;

#define IMW_OFF_NORM_BP		0x000000U
#define IMW_OFF_JUMBO_BP	0x004000U
#define IMW_OFF_TX_RING		0x008000U
#define IMW_OFF_RX_RING		0x028000U
#define IMW_OFF_JUMBO_POOL	0x200000U
#define IMW_OFF_TX_BUF		0x400000U

#define IMW_TX_BUF_SIZE		2048U
#define IMW_TX_TIMEOUT_MS	200U
#define IMW_RX_POLL_BUDGET	32U

struct zx_imw_port_profile {
	u8 port_idx;
	u8 np_port;
	u8 mac_id;
	u8 phy_addr;
	bool is_xmac;
};

struct zx_imw_eth {
	struct udevice *parent;
	void __iomem *nppt;
	void __iomem *pps;
	void __iomem *topcrm;
	void __iomem *gephy;
	void __iomem *idm;
	void __iomem *idm_va;
	void __iomem *rx_pool_va;

	u32 norm_bp_pa;
	u32 jumbo_bp_pa;
	u32 tx_rings_pa;
	u32 rx_rings_pa;
	u32 jumbo_pool_pa;
	u32 tx_buf_pa;
	u32 jumbo_pool_size;

	__be32 *norm_bp_va;
	__be32 *jumbo_bp_va;
	struct zx_imw_tx_desc *tx_rings_va;
	struct zx_imw_rx_desc *rx_rings_va;
	u8 *tx_buf_va;

	u32 norm_wr_idx;
	u32 jumbo_wr_idx;
	u16 tx_prod;
	u16 tx_done;
	u16 rx_idx[ZX_RX_QUEUES];
	u32 poll_queue;

	struct udevice *owner;
	u8 active_mac[ETH_ALEN];
	u32 active_np_port;
	u64 tx_packets;
	u64 rx_packets;

	bool initialized;
	bool held;
	u8 held_queue;
	u32 held_buf_pa;
	u32 held_len;
	u8 *held_pkt;
};

struct zx_imw_port {
	const struct zx_imw_port_profile *profile;
	struct phy_device *phy;
	bool phy_configured;
};

static struct zx_imw_eth *g_eth;

static inline u32 nppt_r(struct zx_imw_eth *eth, u32 off)
{
	return readl(eth->nppt + off);
}

static inline void nppt_w(struct zx_imw_eth *eth, u32 off, u32 val)
{
	writel(val, eth->nppt + off);
}

static inline u32 idm_r(struct zx_imw_eth *eth, u32 off)
{
	return readl(eth->nppt + NPPT_IDM_BASE + off);
}

static inline void idm_w(struct zx_imw_eth *eth, u32 off, u32 val)
{
	writel(val, eth->nppt + NPPT_IDM_BASE + off);
}

static inline void set_clr_bits(void __iomem *reg, u32 set, u32 clr)
{
	writel((readl(reg) & ~clr) | set, reg);
}

static int imw_poll(void __iomem *addr, u32 mask, u32 expected, u32 timeout_ms)
{
	ulong start = get_timer(0);

	while ((readl(addr) & mask) != expected) {
		if (get_timer(start) > timeout_ms)
			return -ETIMEDOUT;
		udelay(10);
	}
	return 0;
}


static int imw_tm_red_write(struct zx_imw_eth *eth, u32 cmd,
			    u32 d1c, u32 d20, u32 d24, u32 d28)
{
	int ret;

	ret = imw_poll(eth->nppt + NPPT_TM_RED_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	nppt_w(eth, NPPT_TM_RED_CMD, cmd);
	nppt_w(eth, NPPT_TM_RED_D3, d28);
	nppt_w(eth, NPPT_TM_RED_D2, d24);
	nppt_w(eth, NPPT_TM_RED_D1, d20);
	nppt_w(eth, NPPT_TM_RED_D0, d1c);
	return 0;
}

static int imw_spa_write_pkt_type(struct zx_imw_eth *eth, u32 idx, u32 val)
{
	int ret;

	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	nppt_w(eth, NPPT_SPA_CTRL, 0x04000000U | (idx & 0x1ffU));
	nppt_w(eth, NPPT_SPA_DATA, val);
	return imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
}

static int imw_spa_write_port_attr(struct zx_imw_eth *eth, u32 entry)
{
	u32 port = entry >> 21;
	u32 bit0 = (entry >> 20) & 1U;
	u32 mode4 = (entry >> 16) & 0xfU;
	u32 pc = entry & 0xffffU;
	u32 val;
	int ret;

	nppt_w(eth, NPPT_SPA_CTRL, (port << 20) | 0x08000000U);
	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	val = (nppt_r(eth, NPPT_SPA_DATA) & 0xff000000U) |
	      bit0 | (pc << 1) | (mode4 << 15);
	if (port == 15U)
		val &= ~BIT(31);
	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	nppt_w(eth, NPPT_SPA_CTRL, port << 20);
	nppt_w(eth, NPPT_SPA_DATA, val);
	return imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
}

static int imw_spa_set_pkt_filter(struct zx_imw_eth *eth, u32 port)
{
	u32 val;
	int ret;

	nppt_w(eth, NPPT_SPA_CTRL, (port << 20) | 0x0800000aU);
	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	val = (nppt_r(eth, NPPT_SPA_DATA) & 0xf0000000U) | 0x0fffc00cU;
	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	nppt_w(eth, NPPT_SPA_CTRL, (port << 20) | 0x0aU);
	nppt_w(eth, NPPT_SPA_DATA, val);
	return 0;
}

static int imw_spa_set_port_cfg1(struct zx_imw_eth *eth, u32 port)
{
	u32 val;
	int ret;

	nppt_w(eth, NPPT_SPA_CTRL, (port << 20) | 0x08000001U);
	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	val = (nppt_r(eth, NPPT_SPA_DATA) & ~0x00000fffU) | 0x0000088fU;
	ret = imw_poll(eth->nppt + NPPT_SPA_STAT, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	nppt_w(eth, NPPT_SPA_CTRL, (port << 20) | 0x01U);
	nppt_w(eth, NPPT_SPA_DATA, val);
	return 0;
}

static int imw_ppu_init(struct zx_imw_eth *eth)
{
	static const struct zx_imw_ppu_insn {
		u32 hi;
		u32 lo;
	} insns[62] = {
		/* 0x00..0x09: CPU port 15 TX; LAN direct forward */
		{ 0x07000000U, 0x18280523U }, /* 0x00: SPR0 <= KEY[0x028] (outport) */
		{ 0x07004000U, 0x18100523U }, /* 0x01: SPR1 <= KEY[0x010] (qid) */
		{ 0x00000000U, 0x00000000U }, /* 0x02: NOP */
		{ 0x02900000U, 0x80014005U }, /* 0x03: if outport == 0 goto 0x0a */
		{ 0x04000000U, 0x0000029bU }, /* 0x04: WB[0x029b] <= SPR0 */
		{ 0x04000008U, 0x0000011bU }, /* 0x05: WB[0x011b] <= SPR1 */
		{ 0x00180000U, 0x00000000U }, /* 0x06: END THREAD & FORWARD */
		{ 0x00000000U, 0x00000000U }, { 0x00000000U, 0x00000000U },
		{ 0x00000000U, 0x00000000U },
		/* 0x0a..0x2b: CPU TX -> PON port 0 */
		{ 0x07010000U, 0x18600523U }, { 0x0704c000U, 0x18680523U },
		{ 0x07024000U, 0x18d80523U }, { 0x0504a026U, 0x00000522U },
		{ 0x07014000U, 0x18380527U }, { 0x01050000U, 0x0000052fU },
		{ 0x00000000U, 0x00000000U }, { 0x05028224U, 0x40000520U },
		{ 0x0505002cU, 0x8000052dU }, { 0x02900050U, 0x4002a020U },
		{ 0x020500a0U, 0x000101efU }, { 0x00000000U, 0x00000000U },
		{ 0x0700c000U, 0x18100523U }, { 0x07014000U, 0x18500527U },
		{ 0x0707c000U, 0x18400527U }, { 0x00000000U, 0x00000000U },
		{ 0x0500ce4cU, 0x00000528U }, { 0x01013000U, 0x00000520U },
		{ 0x05014048U, 0x0000052fU }, { 0x0507a4a0U, 0x0000052dU },
		{ 0x0107d800U, 0x06002821U }, { 0x00000000U, 0x00000000U },
		{ 0x04000000U, 0x0000029bU }, { 0x04000018U, 0x0000011bU },
		{ 0x04000028U, 0x0000051fU }, { 0x040000f8U, 0x0000041fU },
		{ 0x0707c000U, 0x18480527U }, { 0x00000000U, 0x00000000U },
		{ 0x0507809cU, 0x0000052bU }, { 0x05079c94U, 0x00000521U },
		{ 0x0507e69fU, 0x40000522U }, { 0x00000000U, 0x00000000U },
		{ 0x040000f8U, 0x0000049fU }, { 0x00180000U, 0x00000000U },
		/* 0x2c..0x3d: PON/UNI ingress -> CPU port 15 */
		{ 0x07000000U, 0x18280523U }, { 0x07004000U, 0x18100523U },
		{ 0x0707c000U, 0x18500523U }, { 0x07010000U, 0x18380523U },
		{ 0x01000400U, 0x1e000525U }, { 0x01004e03U, 0x26000528U },
		{ 0x0107f000U, 0x00000520U }, { 0x02900026U, 0x400ec466U },
		{ 0x01012000U, 0x02000520U }, { 0x00000000U, 0x00000000U },
		{ 0x04000020U, 0x0000039bU }, { 0x04000000U, 0x0000029bU },
		{ 0x04000008U, 0x0000011bU }, { 0x040000f8U, 0x0000051bU },
		{ 0x00180000U, 0x00000000U }, { 0x00000000U, 0x00000000U },
		{ 0x00000000U, 0x00000000U }, { 0x00000000U, 0x00000000U },
	};
	static const u32 port_attrs[9] = {
		0x0010002cU, 0x0031002cU, 0x0052002cU, 0x0073002cU,
		0x0094002cU, 0x00b5002cU, 0x00d6002cU, 0x00f7002cU,
		0x01f80000U,
	};
	static const u32 filter_ports[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 15 };
	static const u32 pon_pkt_types[4] = { 0x100U, 0x180U, 0x101U, 0x181U };
	static const u32 cpu_pkt_types[4] = { 0x000U, 0x080U, 0x001U, 0x081U };
	u32 grp, slot;
	int i, ret;

	set_clr_bits(eth->pps + 0x09043c, 0x6U, 0);
	for (grp = 0; grp < 4096U; grp++) {
		ret = imw_poll(eth->pps + 0x090d04, BIT(0), BIT(0), 50);
		if (ret)
			return ret;
		for (slot = 0; slot < 4; slot++) {
			u32 idx = grp * 4U + slot;
			u32 lo = idx < ARRAY_SIZE(insns) ? insns[idx].lo : 0x00000040U;
			u32 hi = idx < ARRAY_SIZE(insns) ? insns[idx].hi : 0x00180000U;
			writel(lo, eth->pps + 0x090d0c + slot * 8U);
			writel(hi, eth->pps + 0x090d0c + slot * 8U + 4U);
		}
		writel(grp, eth->pps + 0x090d00);
		ret = imw_poll(eth->pps + 0x090d00, BIT(0), BIT(0), 50);
		if (ret) {
			printf("[IMW] PPU group %u write timeout\n", grp);
			return ret;
		}
	}

	for (i = 0; i < ARRAY_SIZE(port_attrs); i++) {
		ret = imw_spa_write_port_attr(eth, port_attrs[i]);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(pon_pkt_types); i++) {
		ret = imw_spa_write_pkt_type(eth, pon_pkt_types[i], 0x00f2802cU);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(cpu_pkt_types); i++) {
		ret = imw_spa_write_pkt_type(eth, cpu_pkt_types[i], 0x00f28000U);
		if (ret)
			return ret;
	}
	for (i = 0; i < 64; i++) {
		ret = imw_poll(eth->pps + 0x0800d0, BIT(0), BIT(0), 50);
		if (ret)
			return ret;
		writel(0, eth->pps + 0x0800d8);
		writel((u32)i, eth->pps + 0x0800d4);
	}
	ret = imw_poll(eth->pps + 0x0800d0, BIT(0), BIT(0), 50);
	if (ret)
		return ret;
	nppt_w(eth, 0x2040, 0x0fa0000cU);
	nppt_w(eth, 0x2044, 0x3e80000cU);
	for (i = 0; i < 4; i++)
		nppt_w(eth, 0x8284 + i * 4, 0x81008100U);
	for (i = 0; i < ARRAY_SIZE(filter_ports); i++) {
		ret = imw_spa_set_port_cfg1(eth, filter_ports[i]);
		if (ret)
			return ret;
		ret = imw_spa_set_pkt_filter(eth, filter_ports[i]);
		if (ret)
			return ret;
	}
	nppt_w(eth, 0xc008, 0x00000009U);
	nppt_w(eth, 0xc000, 0x00003e00U);
	nppt_w(eth, 0xc004, 0x00003fffU);
	nppt_w(eth, 0xc05c, 0x3d003d00U);
	return 0;
}

static int imw_usch_uopc_init(struct zx_imw_eth *eth)
{
	u32 v, t;
	int ret;

	set_clr_bits(eth->nppt + 0x28000, 0x0cU, 0x73U);
	nppt_w(eth, 0x28004, 0x0ee6b280U);
	nppt_w(eth, 0x28024, 0x14U);
	nppt_w(eth, 0x28028, 0x400U);
	for (t = 0; t < 40; t++)
		nppt_w(eth, 0x28340 + t * 4U, 0x000000ffU);

	v = nppt_r(eth, 0x30010);
	if (((v >> 16) & 0x3U) != 0x3U) {
		set_clr_bits(eth->nppt + 0x30010, 0x3U, 0);
		ret = imw_poll(eth->nppt + 0x30010, 0x3U << 16, 0x3U << 16, 50);
		if (ret) {
			printf("[IMW] UOPC RAM init status=0x%08x\n", nppt_r(eth, 0x30010));
			return ret;
		}
	}
	ret = imw_poll(eth->nppt + 0x30000, BIT(3), 0, 50);
	if (ret)
		return ret;
	set_clr_bits(eth->nppt + 0x30000, BIT(3), 0x38U);
	ret = imw_poll(eth->nppt + 0x30000, BIT(3), 0, 50);
	if (ret)
		return ret;
	nppt_w(eth, 0x30200, (nppt_r(eth, 0x30200) & 0xff000000U) | 0x00090a08U);
	nppt_w(eth, 0x30204, 0x0001ffffU);
	set_clr_bits(eth->nppt + 0x30208, 0, 0xffU);
	nppt_w(eth, 0x3020c, 0xaaa95554U);
	set_clr_bits(eth->nppt + 0x30210, 0x2U, 0x3U);
	nppt_w(eth, 0x30218, 0x1c120800U);
	nppt_w(eth, 0x3021c, 0x443a3026U);
	nppt_w(eth, 0x30220, 0x6a61584eU);
	nppt_w(eth, 0x30224, 0x8e857c73U);
	set_clr_bits(eth->nppt + 0x30228, 0x97U, 0xffU);
	set_clr_bits(eth->nppt + 0x30254, 0x00100010U, 0x0fff0fffU);
	set_clr_bits(eth->nppt + 0x30258, 0x00000010U, 0x00000fffU);
	nppt_w(eth, 0x3004c, (nppt_r(eth, 0x3004c) & 0xff000000U) | 0x00060606U);
	set_clr_bits(eth->nppt + 0x30000, BIT(3), 0);
	ret = imw_poll(eth->nppt + 0x30000, BIT(3), 0, 50);
	if (ret)
		return ret;
	set_clr_bits(eth->nppt + 0x30004, BIT(0), 0);
	return 0;
}

static void imw_mac_reset_bits(struct zx_imw_eth *eth, u32 mask)
{
	set_clr_bits(eth->nppt + NPPT_RST_CTRL, 0, mask);
	udelay(400);
	set_clr_bits(eth->nppt + NPPT_RST_CTRL, mask, 0);
	udelay(100);
}

static int imw_np_reset_and_init(struct zx_imw_eth *eth)
{
	u32 v, q;
	int ret;

	set_clr_bits(eth->topcrm + 0x04, 0x30U, 0);
	set_clr_bits(eth->topcrm + 0x0c, 0x07700033U, 0);
	set_clr_bits(eth->topcrm + 0x44, 0x311U, 0);
	set_clr_bits(eth->topcrm + 0x48, 0x1fd7U, 0);
	udelay(100);

	v = readl(eth->gephy + 0x200018);
	if ((v & 0x1ffU) != 0x1ffU) {
		writel(v | 0x1ffU, eth->gephy + 0x200018);
		mdelay(5);
	}

	nppt_w(eth, NPPT_SIPC_CTRL, 2U);
	idm_w(eth, IDM_INT_MASK, 0xffffffffU);

	v = readl(eth->pps + 0x000c);
	if ((v & 0x7abffU) != 0x7abffU) {
		writel(v | 0x7abffU, eth->pps + 0x000c);
		mdelay(2);
	}
	ret = imw_poll(eth->pps + 0x040008, 0x1fU, 0x1fU, 200);
	if (ret) {
		printf("[IMW] SE_PARSER init timeout 0x%08x\n", readl(eth->pps + 0x040008));
		return ret;
	}
	ret = imw_poll(eth->pps + 0x048084, 0x1U, 0x1U, 200);
	if (ret) {
		printf("[IMW] SE_SMMU0 init timeout 0x%08x\n", readl(eth->pps + 0x048084));
		return ret;
	}

	if (nppt_r(eth, NPPT_RST_CTRL) != 0xffffffffU) {
		nppt_w(eth, NPPT_RST_CTRL, 0xffffffffU);
		udelay(100);
	}
	ret = imw_poll(eth->nppt + NPPT_GREG_INIT_STAT, 0x1fdU, 0x1fdU, 200);
	if (ret) {
		printf("[IMW] greg_init timeout 0x%08x\n", nppt_r(eth, NPPT_GREG_INIT_STAT));
		return ret;
	}

	set_clr_bits(eth->nppt + 0x2c0014, 0x01ffffffU, 0);
	set_clr_bits(eth->nppt + 0x2c0018, 0x0fffffffU, 0);
	nppt_w(eth, 0x04010, 0x00001042U);
	nppt_w(eth, 0x0068, 0x28000800U);
	nppt_w(eth, 0x006c, 0x000005eeU);
	nppt_w(eth, 0x20078, 0x000005eeU);
	nppt_w(eth, 0x10004, 0x7U);
	ret = imw_poll(eth->nppt + 0x10004, 0x7U, 0, 50);
	if (ret)
		printf("[IMW] ISU ring init timeout 0x%08x\n", nppt_r(eth, 0x10004));
	nppt_w(eth, 0x10000, 0x0aU);
	nppt_w(eth, 0x10040, 0x01010202U);
	set_clr_bits(eth->nppt + 0x14000, BIT(0), 0);

	for (q = 0; q < 4U; q++)
		set_clr_bits(eth->nppt + 0x0034U + q * 4U, 0x40000U, 0);
	set_clr_bits(eth->nppt + 0x004cU, 0x10000U, 0);
	set_clr_bits(eth->nppt + 0x00d0U, 0x410U, 0);
	set_clr_bits(eth->nppt + 0x00d4U, 0x410U, 0);

	nppt_w(eth, 0x3c000, 0);
	nppt_w(eth, 0x24060, 0x5000U);
	nppt_w(eth, 0x24014, 0x4bb84fa0U);
	nppt_w(eth, 0x24018, 0);
	nppt_w(eth, NPPT_QMG_CTRL, 0xfU);
	ret = imw_poll(eth->nppt + NPPT_QMG_STAT, 0xfU, 0xfU, 100);
	if (ret) {
		printf("[IMW] QMG ERAM init timeout 0x%08x\n", nppt_r(eth, NPPT_QMG_STAT));
		return ret;
	}

	nppt_w(eth, 0x20004, 4U);
	nppt_w(eth, 0x20084, 0x4eff4effU);
	nppt_w(eth, 0x20088, 0x4effU);
	for (q = 0; q <= 0x190U; q++) {
		ret = imw_tm_red_write(eth, q, 0, 0, 0, 0);
		if (ret)
			return ret;
	}
	for (q = 0; q < 0x190U; q++) {
		u32 cfg = (q >= 0x140U) ? 0x040000b0U : 0x04000020U;
		ret = imw_tm_red_write(eth, q | 0x00800000U, cfg, 0, 0, 0);
		if (ret)
			return ret;
	}
	ret = imw_tm_red_write(eth, 0x190U | 0x00800000U, 0x010000b0U, 0, 0, 0);
	if (ret)
		return ret;
	for (q = 0; q <= 0x190U; q++) {
		ret = imw_tm_red_write(eth, q | 0x01000000U,
				       0xff803fffU, 0x0100ff80U,
				       0x00100200U, 0x00000020U);
		if (ret)
			return ret;
	}
	nppt_w(eth, 0x20040, 0x1fffU);
	nppt_w(eth, 0x20050, 0x1fffU);
	nppt_w(eth, 0x20060, 0x1fffU);
	nppt_w(eth, 0x20064, 0x1fffU);
	nppt_w(eth, 0x20068, 0x1fffU);
	set_clr_bits(eth->nppt + 0x2c000, 0x3000U, BIT(0));
	nppt_w(eth, 0x343c4, 0);

	ret = imw_usch_uopc_init(eth);
	if (ret)
		return ret;
	return imw_ppu_init(eth);
}

static void imw_sopc_send_enable(struct zx_imw_eth *eth, u8 mac_id)
{
	imw_poll(eth->nppt + 0x34000 + (0xa5U + mac_id) * 4U, BIT(0), BIT(0), 20);
	nppt_w(eth, 0x34000 + (0xacU + mac_id) * 4U, 1U);
}

static void imw_smac_init(struct zx_imw_eth *eth, u8 mac_id)
{
	u32 base = NPPT_SMAC_BASE(mac_id);
	u32 uni_off = (mac_id + 5U) * 4U;

	set_clr_bits(eth->nppt + uni_off, 0, ~0xfc7fffffU);
	nppt_w(eth, base + 0x000, 0x00ba2203U);
	imw_mac_reset_bits(eth, BIT(mac_id));
	nppt_w(eth, base + 0x000, 0x00ba2200U);
	nppt_w(eth, base + 0x004, 0x3fffU);
	nppt_w(eth, base + 0x008, 0x80000001U);
	set_clr_bits(eth->nppt + base + 0xb00, 0x200U, 0);
	nppt_w(eth, base + 0x0e0, 0x00011200U);
	set_clr_bits(eth->nppt + base + 0xd00, 0x2U, 0);
	set_clr_bits(eth->nppt + base + 0xd30, 0x20U, 0);
	set_clr_bits(eth->nppt + NPPT_SOPC_HALF_MODE, 0, BIT(mac_id));
	imw_sopc_send_enable(eth, mac_id);
}

static void imw_set_local_mac(struct zx_imw_eth *eth, const u8 *mac)
{
	nppt_w(eth, NPPT_SPA_LOCAL_MAC_LO,
	       ((u32)mac[2] << 24) | ((u32)mac[3] << 16) |
	       ((u32)mac[4] << 8) | (u32)mac[5]);
	nppt_w(eth, NPPT_SPA_LOCAL_MAC_HI,
	       ((u32)mac[0] << 8) | (u32)mac[1]);
}

static int imw_idm_init(struct zx_imw_eth *eth)
{
	u32 i, v, norm_rem, jumbo_rem;
	u8 *idm = (u8 *)eth->idm_va;

	memset(idm, 0, 0x500000);
	flush_dcache_range((unsigned long)idm,
			   ALIGN((unsigned long)idm + 0x500000, ARCH_DMA_MINALIGN));
	eth->norm_bp_va = (__be32 *)(idm + IMW_OFF_NORM_BP);
	eth->jumbo_bp_va = (__be32 *)(idm + IMW_OFF_JUMBO_BP);
	eth->tx_rings_va = (struct zx_imw_tx_desc *)(idm + IMW_OFF_TX_RING);
	eth->rx_rings_va = (struct zx_imw_rx_desc *)(idm + IMW_OFF_RX_RING);
	eth->tx_buf_va = idm + IMW_OFF_TX_BUF;
	eth->norm_bp_pa = G7615_IDM_BASE + IMW_OFF_NORM_BP;
	eth->jumbo_bp_pa = G7615_IDM_BASE + IMW_OFF_JUMBO_BP;
	eth->tx_rings_pa = G7615_IDM_BASE + IMW_OFF_TX_RING;
	eth->rx_rings_pa = G7615_IDM_BASE + IMW_OFF_RX_RING;
	eth->jumbo_pool_pa = G7615_IDM_BASE + IMW_OFF_JUMBO_POOL;
	eth->tx_buf_pa = G7615_IDM_BASE + IMW_OFF_TX_BUF;

	for (i = 0; i < ZX_BP_NORM_CNT; i++)
		eth->norm_bp_va[i] = cpu_to_be32(G7615_SEDDR_BASE + i * 0x1000U);
	eth->norm_wr_idx = ZX_BP_NORM_CNT;
	for (i = 0; i < ZX_BP_JUMBO_CNT; i++)
		eth->jumbo_bp_va[i] = cpu_to_be32(eth->jumbo_pool_pa +
						  i * ZX_BP_JUMBO_STRIDE);
	eth->jumbo_wr_idx = ZX_BP_JUMBO_CNT;

	flush_dcache_range((unsigned long)eth->norm_bp_va,
			   ALIGN((unsigned long)eth->norm_bp_va +
				 ZX_BP_RING_DEPTH * sizeof(__be32), ARCH_DMA_MINALIGN));
	flush_dcache_range((unsigned long)eth->jumbo_bp_va,
			   ALIGN((unsigned long)eth->jumbo_bp_va +
				 ZX_BP_RING_DEPTH * sizeof(__be32), ARCH_DMA_MINALIGN));

	idm_w(eth, IDM_INT_MASK, 0xffffffffU);
	imw_mac_reset_bits(eth, NPPT_RST_IDM);
	idm_w(eth, IDM_INT_MASK, 0xffffffffU);
	idm_w(eth, IDM_INT_ROUTE_CPU, IDM_CPU_IRQ_MASK);
	idm_w(eth, 0x048, 0);
	idm_w(eth, 0x04c, 0);
	idm_w(eth, 0x050, 0);

	v = (idm_r(eth, IDM_CTRL) & 0x800fffffU) | 0x01ff0007U;
	idm_w(eth, IDM_CTRL, v);

	idm_w(eth, 0x054, 0x06060606U);
	idm_w(eth, 0x058, 0x00060606U);
	idm_w(eth, 0x05c, 0x07070707U);
	idm_w(eth, 0x060, 0x07070707U);
	idm_w(eth, 0x3fc, 0x00000f49U);
	idm_w(eth, 0x0bc, 0);
	idm_w(eth, 0x2c8, (idm_r(eth, 0x2c8) & 0xc0ffffffU) | 0x12000000U);
	idm_w(eth, IDM_RX_HEADROOM, ZX_RX_HEADROOM);
	idm_w(eth, 0x10c, 0x100U);
	idm_w(eth, 0x110, 0x100U);
	idm_w(eth, 0x010, 0x80U);
	for (i = 0x014U; i <= 0x034U; i += 4U)
		idm_w(eth, i, 0x00800080U);
	idm_w(eth, 0x038, 0xc350U);
	idm_w(eth, 0x070, 0x3e8U);
	idm_w(eth, 0x074, 0x210U);
	idm_w(eth, 0x090, 0x14U);
	idm_w(eth, 0x094, 0x1U);

	idm_w(eth, IDM_NORM_BP_RING_PA, eth->norm_bp_pa);
	idm_w(eth, IDM_JUMBO_BP_RING_PA, eth->jumbo_bp_pa);
	wmb();
	norm_rem = ZX_BP_NORM_CNT;
	jumbo_rem = ZX_BP_JUMBO_CNT;
	while (norm_rem > 0 || jumbo_rem > 0) {
		u32 nc = norm_rem > 0x3ffU ? 0x3ffU : norm_rem;
		u32 jc = jumbo_rem > 0x3ffU ? 0x3ffU : jumbo_rem;

		idm_w(eth, IDM_BP_ADD, nc | (jc << 16));
		norm_rem -= nc;
		jumbo_rem -= jc;
	}
	idm_w(eth, 0x0c0, 0);

	idm_w(eth, IDM_CTRL, idm_r(eth, IDM_CTRL) & 0x8fffffffU);
	idm_w(eth, IDM_RING_CFG, 0x04000000U);
	idm_w(eth, IDM_TX_RING_PA, eth->tx_rings_pa);
	idm_w(eth, IDM_RX_RING_PA, eth->rx_rings_pa);
	eth->tx_done = idm_r(eth, IDM_CPU_TX_DONE) & 0xffffU;
	eth->tx_prod = eth->tx_done;
	memset(eth->rx_idx, 0, sizeof(eth->rx_idx));
	eth->poll_queue = 0;
	printf("[IMW] IDM ready ctrl=%08x cfg=%08x norm_bp=%x jumbo_bp=%x tx_done=%x\n",
	       idm_r(eth, IDM_CTRL), idm_r(eth, IDM_RING_CFG),
	       idm_r(eth, IDM_NORM_BP_FREE), idm_r(eth, IDM_JUMBO_BP_FREE),
	       eth->tx_done);
	return 0;
}

static void imw_bp_refill_norm(struct zx_imw_eth *eth, u32 buf_pa)
{
	eth->norm_bp_va[eth->norm_wr_idx] = cpu_to_be32(buf_pa);
	flush_dcache_range((unsigned long)&eth->norm_bp_va[eth->norm_wr_idx],
			   ALIGN((unsigned long)&eth->norm_bp_va[eth->norm_wr_idx] +
				 sizeof(__be32), ARCH_DMA_MINALIGN));
	eth->norm_wr_idx = (eth->norm_wr_idx + 1U) & (ZX_BP_RING_DEPTH - 1U);
	idm_w(eth, IDM_BP_ADD, 1U);
}

static void imw_bp_refill_jumbo(struct zx_imw_eth *eth, u32 buf_pa)
{
	eth->jumbo_bp_va[eth->jumbo_wr_idx] = cpu_to_be32(buf_pa);
	flush_dcache_range((unsigned long)&eth->jumbo_bp_va[eth->jumbo_wr_idx],
			   ALIGN((unsigned long)&eth->jumbo_bp_va[eth->jumbo_wr_idx] +
				 sizeof(__be32), ARCH_DMA_MINALIGN));
	eth->jumbo_wr_idx = (eth->jumbo_wr_idx + 1U) & (ZX_BP_RING_DEPTH - 1U);
	idm_w(eth, IDM_BP_ADD, 1U << 16);
}

static int imw_send(struct zx_imw_eth *eth, const void *packet, int length,
		    u8 np_port)
{
	struct zx_imw_tx_desc *desc;
	unsigned int wire_len;
	u32 slot;
	u16 expected;
	ulong start;
	int ret = 0;

	if (length < ETH_HLEN || length > 1518)
		return -EMSGSIZE;
	wire_len = length < ETH_ZLEN ? ETH_ZLEN : length;
	slot = eth->tx_prod & (ZX_RING_DESC_DEPTH - 1U);
	desc = &eth->tx_rings_va[slot];
	memset(eth->tx_buf_va, 0, wire_len);
	memcpy(eth->tx_buf_va, packet, length);
	memset(desc, 0, sizeof(*desc));
	desc->buf_pa = cpu_to_le32(eth->tx_buf_pa);
	desc->len_type = cpu_to_le16(((u16)wire_len & 0x3fffU) << 1);
	desc->offset = 0;
	desc->inport_flags = 0x0fU;
	desc->outport_ctrl = 0x40U | (np_port & 0x3fU);

	flush_dcache_range((unsigned long)eth->tx_buf_va,
			   ALIGN((unsigned long)eth->tx_buf_va + wire_len,
				 ARCH_DMA_MINALIGN));
	flush_dcache_range((unsigned long)desc,
			   ALIGN((unsigned long)desc + sizeof(*desc),
				 ARCH_DMA_MINALIGN));
	wmb();
	eth->tx_prod++;
	expected = eth->tx_prod;
	idm_w(eth, IDM_CPU_TX_DOORBELL, 1U << 17);

	start = get_timer(0);
	while ((idm_r(eth, IDM_CPU_TX_DONE) & 0xffffU) != (expected & 0xffffU)) {
		if (get_timer(start) > IMW_TX_TIMEOUT_MS) {
			ret = -ETIMEDOUT;
			break;
		}
		udelay(10);
	}
	if (!ret) {
		eth->tx_done = expected;
		eth->tx_packets++;
		if (eth->tx_packets == 1)
			printf("[IMW-TX] dst=%pM len=%d wire=%u np_port=%u desc=%08x/%04x/%02x/%02x/%02x\n",
			       packet, length, wire_len, np_port,
			       le32_to_cpu(desc->buf_pa), le16_to_cpu(desc->len_type),
			       desc->inport_flags, desc->outport_ctrl,
			       le32_to_cpu(desc->omci_ctrl));
	} else {
		printf("[IMW-TX] timeout len=%d np_port=%u prod=%u done_reg=%04x expected=%04x desc=%08x/%04x/%02x/%02x\n",
		       length, np_port, eth->tx_prod,
		       idm_r(eth, IDM_CPU_TX_DONE) & 0xffffU, expected & 0xffffU,
		       le32_to_cpu(desc->buf_pa), le16_to_cpu(desc->len_type),
		       desc->inport_flags, desc->outport_ctrl);
	}
	return ret;
}

static int imw_recv(struct zx_imw_eth *eth, u8 **packet, int *plen, u8 *pq)
{
	u32 tries;

	if (eth->held)
		return -EBUSY;
	for (tries = 0; tries < IMW_RX_POLL_BUDGET; tries++) {
		u32 q, start_q = eth->poll_queue;
		u32 avail = 0, pair_reg = 0;
		u32 idx, buf_pa, len_flags, len, sport;
		struct zx_imw_rx_desc *desc;
		u8 *frame;

		for (q = 0; q < ZX_RX_QUEUES; q++) {
			u32 cand = (start_q + q) % ZX_RX_QUEUES;

			pair_reg = idm_r(eth, IDM_RX_CNT_BASE + (cand >> 1) * 4U);
			avail = (cand & 1U) ? ((pair_reg >> 16) & 0xffffU) :
					       (pair_reg & 0xffffU);
			if (avail) {
				q = cand;
				break;
			}
		}
		if (q >= ZX_RX_QUEUES)
			return -EAGAIN;
		eth->poll_queue = (q + 1U) % ZX_RX_QUEUES;
		idx = eth->rx_idx[q];
		desc = &eth->rx_rings_va[q * ZX_RING_DESC_DEPTH + idx];
		eth->rx_idx[q] = (idx + 1U) & (ZX_RING_DESC_DEPTH - 1U);
		invalidate_dcache_range((unsigned long)desc,
					ALIGN((unsigned long)desc + sizeof(*desc),
					      ARCH_DMA_MINALIGN));
		buf_pa = le32_to_cpu(desc->buf_pa);
		len_flags = le16_to_cpu(desc->len_flags);
		len = len_flags & 0x3fffU;
		sport = desc->sport_flags & 0x3fU;
		if (eth->rx_packets < 4)
			printf("[IMW-RX] q=%u cnt=%u idx=%u dma=%08x lf=%04x sport=%u len=%u\n",
			       q, avail, idx, buf_pa, len_flags, sport, len);
		if (!buf_pa) {
			idm_w(eth, IDM_CPU_RX_ACK, 1U | (q << 12));
			continue;
		}
		if ((len_flags & BIT(14)) || len < ETH_HLEN || len > 1518) {
			if (len_flags & BIT(14))
				imw_bp_refill_jumbo(eth, buf_pa);
			else if (buf_pa >= G7615_SEDDR_BASE &&
				 buf_pa < G7615_SEDDR_BASE + ZX_BP_NORM_CNT * 0x1000U)
				imw_bp_refill_norm(eth, buf_pa);
			idm_w(eth, IDM_CPU_RX_ACK, 1U | (q << 12));
			continue;
		}
		if (buf_pa < G7615_SEDDR_BASE ||
		    buf_pa >= G7615_SEDDR_BASE + ZX_BP_NORM_CNT * 0x1000U) {
			idm_w(eth, IDM_CPU_RX_ACK, 1U | (q << 12));
			continue;
		}
		frame = (u8 *)eth->rx_pool_va + (buf_pa - G7615_SEDDR_BASE) +
			ZX_RX_HEADROOM;
		invalidate_dcache_range((unsigned long)frame,
					ALIGN((unsigned long)frame + len,
					      ARCH_DMA_MINALIGN));
		eth->held = true;
		eth->held_queue = q;
		eth->held_buf_pa = buf_pa;
		eth->held_len = len;
		eth->held_pkt = frame;
		*packet = frame;
		*plen = len;
		*pq = q;
		eth->rx_packets++;
		return 0;
	}
	return -EAGAIN;
}

static void imw_free_pkt(struct zx_imw_eth *eth)
{
	if (!eth->held)
		return;
	imw_bp_refill_norm(eth, eth->held_buf_pa);
	idm_w(eth, IDM_CPU_RX_ACK, 1U | ((u32)eth->held_queue << 12));
	eth->held = false;
}

static int imw_phy_hw_init(struct phy_device *phy)
{
	int bmcr, ret;

	ret = phy_write(phy, MDIO_DEVAD_NONE, 0x17, 0x2448);
	if (ret < 0)
		return ret;
	ret = phy_write(phy, MDIO_DEVAD_NONE, 0x15, 0x0000);
	if (ret < 0)
		return ret;
	bmcr = phy_read(phy, MDIO_DEVAD_NONE, MII_BMCR);
	if (bmcr < 0)
		return bmcr;
	if (bmcr == 0xffff)
		return -ENODEV;
	bmcr &= ~BMCR_PDOWN;
	bmcr |= BMCR_ANENABLE | BMCR_ANRESTART;
	return phy_write(phy, MDIO_DEVAD_NONE, MII_BMCR, bmcr);
}

static int imw_phy_wait_link(struct phy_device *phy)
{
	const int ready = BMSR_LSTATUS | BMSR_ANEGCOMPLETE;
	ulong start = get_timer(0);
	int status, ret;

	phy->link = 0;
	phy->autoneg = AUTONEG_ENABLE;
	do {
		status = phy_read(phy, MDIO_DEVAD_NONE, MII_BMSR);
		if (status < 0)
			return status;
		if (status == 0xffff)
			return -ENODEV;
		status = phy_read(phy, MDIO_DEVAD_NONE, MII_BMSR);
		if (status < 0)
			return status;
		if (status == 0xffff)
			return -ENODEV;
		if ((status & ready) == ready) {
			ret = genphy_parse_link(phy);
			if (!ret)
				phy->link = 1;
			return ret;
		}
		if (ctrlc())
			return -EINTR;
		mdelay(50);
	} while (get_timer(start) < CONFIG_PHY_ANEG_TIMEOUT);
	return -ETIMEDOUT;
}

static int imw_smac_link_up(struct zx_imw_eth *eth, u8 mac_id,
			    int speed, int duplex)
{
	u32 smac = NPPT_SMAC_BASE(mac_id);
	u32 ctrl = nppt_r(eth, smac) & ~0x3U;

	if (speed == SPEED_1000) {
		ctrl = (duplex == DUPLEX_FULL) ?
		       ((ctrl & ~0x8000U) | 0x2000U) : (ctrl & ~0xa000U);
	} else if (speed == SPEED_100) {
		ctrl = (duplex == DUPLEX_FULL) ?
		       (ctrl | 0xe000U) : ((ctrl & ~0x2000U) | 0xc000U);
	} else {
		ctrl = (duplex == DUPLEX_FULL) ?
		       ((ctrl | 0xa000U) & ~0x4000U) :
		       ((ctrl & ~0x6000U) | 0x8000U);
	}
	imw_mac_reset_bits(eth, BIT(mac_id));
	nppt_w(eth, smac + 0x000, ctrl);
	if (duplex == DUPLEX_FULL)
		set_clr_bits(eth->nppt + NPPT_SOPC_HALF_MODE, 0, BIT(mac_id));
	else
		set_clr_bits(eth->nppt + NPPT_SOPC_HALF_MODE, BIT(mac_id), 0);
	nppt_w(eth, smac + 0x004, 0x3fffU);
	nppt_w(eth, smac + 0x008, 0x80000001U);
	set_clr_bits(eth->nppt + smac + 0xb00, 0x200U, 0);
	nppt_w(eth, smac + 0x0e0, 0x00011200U);
	if (duplex == DUPLEX_FULL) {
		set_clr_bits(eth->nppt + smac + 0xd00, 0x2U, 0);
		set_clr_bits(eth->nppt + smac + 0xd30, 0x20U, 0);
	} else {
		set_clr_bits(eth->nppt + smac + 0xd00, 0, 0x2U);
		set_clr_bits(eth->nppt + smac + 0xd30, 0, 0x20U);
	}
	imw_sopc_send_enable(eth, mac_id);
	nppt_w(eth, smac + 0x000, ctrl | 0x3U);
	return 0;
}

static void imw_smac_link_down(struct zx_imw_eth *eth, u8 mac_id)
{
	set_clr_bits(eth->nppt + NPPT_SMAC_BASE(mac_id) + 0x000, 0, 0x3U);
}

static int imw_ensure_init(struct zx_imw_eth *eth)
{
	int ret, i;

	if (eth->initialized)
		return 0;
	ret = imw_np_reset_and_init(eth);
	if (ret) {
		printf("[IMW] NP reset/init failed: %d\n", ret);
		return ret;
	}
	ret = imw_idm_init(eth);
	if (ret) {
		printf("[IMW] IDM init failed: %d\n", ret);
		return ret;
	}
	for (i = 1; i <= 3; i++)
		imw_smac_init(eth, i);
	nppt_w(eth, NPPT_SIPC_CTRL, 0x3U);
	eth->initialized = true;
	printf("[IMW] native ZX279132 Ethernet ready (immortalwrt-wen model, 62-insn PPU)\n");
	return 0;
}

static const struct zx_imw_port_profile imw_profiles[ZX_NR_PORTS] = {
	{ .port_idx = 0, .np_port = 6, .mac_id = 1, .phy_addr = 1,  .is_xmac = true },
	{ .port_idx = 1, .np_port = 2, .mac_id = 1, .phy_addr = 11, .is_xmac = false },
	{ .port_idx = 2, .np_port = 3, .mac_id = 2, .phy_addr = 12, .is_xmac = false },
	{ .port_idx = 3, .np_port = 4, .mac_id = 3, .phy_addr = 13, .is_xmac = false },
};

static int imw_parent_probe(struct udevice *dev)
{
	struct zx_imw_eth *eth = dev_get_priv(dev);

	memset(eth, 0, sizeof(*eth));
	eth->parent = dev;
	eth->nppt = dev_remap_addr_index(dev, 0);
	eth->pps = dev_remap_addr_index(dev, 1);
	eth->topcrm = dev_remap_addr_index(dev, 2);
	eth->gephy = dev_remap_addr_index(dev, 3);
	if (!eth->nppt || !eth->pps || !eth->topcrm || !eth->gephy)
		return -EINVAL;
	eth->idm_va = map_sysmem(G7615_IDM_BASE, G7615_IDM_SIZE);
	eth->rx_pool_va = map_sysmem(G7615_SEDDR_BASE, G7615_SEDDR_SIZE);
	if (!eth->idm_va || !eth->rx_pool_va)
		return -ENOMEM;
	g_eth = eth;
	printf("[IMW] probe: nppt=%p pps=%p topcrm=%p gephy=%p\n",
	       eth->nppt, eth->pps, eth->topcrm, eth->gephy);
	return 0;
}

static int imw_port_bind(struct udevice *dev)
{
	const char *label = dev_read_string(dev, "label");

	if (!label || !*label)
		return -EINVAL;
	return device_set_name(dev, label);
}

static int imw_port_probe(struct udevice *dev)
{
	struct zx_imw_port *port = dev_get_priv(dev);
	u32 reg;
	int ret;

	ret = dev_read_u32(dev, "reg", &reg);
	if (ret || reg < 1 || reg >= ZX_NR_PORTS ||
	    dev_read_phy_mode(dev) != PHY_INTERFACE_MODE_GMII)
		return -EINVAL;
	port->profile = &imw_profiles[reg];
	return 0;
}

static int imw_eth_start(struct udevice *dev)
{
	struct zx_imw_eth *eth = dev_get_priv(dev_get_parent(dev));
	struct zx_imw_port *port = dev_get_priv(dev);
	struct eth_pdata *pdata = dev_get_plat(dev);
	int ret;

	if (eth->owner)
		return eth->owner == dev ? 0 : -EBUSY;
	if (!is_valid_ethaddr(pdata->enetaddr))
		return -EINVAL;
	ret = imw_ensure_init(eth);
	if (ret)
		return ret;
	if (!port->phy)
		port->phy = dm_eth_phy_connect(dev);
	if (!port->phy) {
		printf("[IMW] %s: PHY connect failed\n", dev->name);
		return -ENODEV;
	}
	if (!port->phy_configured) {
		ret = phy_config(port->phy);
		if (ret)
			return ret;
		port->phy_configured = true;
	}
	ret = imw_phy_hw_init(port->phy);
	if (ret) {
		printf("[IMW] %s: PHY init failed %d\n", dev->name, ret);
		return ret;
	}
	ret = imw_phy_wait_link(port->phy);
	if (ret) {
		printf("[IMW] %s: PHY link failed (%d)\n", dev->name, ret);
		phy_shutdown(port->phy);
		return ret;
	}
	imw_set_local_mac(eth, pdata->enetaddr);
	ret = imw_smac_link_up(eth, port->profile->mac_id, port->phy->speed,
			       port->phy->duplex);
	if (ret)
		return ret;
	eth->owner = dev;
	eth->active_np_port = port->profile->np_port;
	memcpy(eth->active_mac, pdata->enetaddr, ETH_ALEN);
	printf("[IMW] %s PHY%u SMAC%u np_port=%u, %d Mb/s %s duplex\n",
	       dev->name, port->profile->phy_addr, port->profile->mac_id,
	       port->profile->np_port, port->phy->speed,
	       port->phy->duplex == DUPLEX_FULL ? "full" : "half");
	return 0;
}

static void imw_eth_stop(struct udevice *dev)
{
	struct zx_imw_eth *eth = dev_get_priv(dev_get_parent(dev));
	struct zx_imw_port *port = dev_get_priv(dev);

	if (eth->owner != dev)
		return;
	imw_smac_link_down(eth, port->profile->mac_id);
	eth->owner = NULL;
	eth->active_np_port = 0;
	if (port->phy)
		phy_shutdown(port->phy);
}

static int imw_eth_send(struct udevice *dev, void *packet, int length)
{
	struct zx_imw_eth *eth = dev_get_priv(dev_get_parent(dev));
	struct zx_imw_port *port = dev_get_priv(dev);

	if (eth->owner != dev)
		return -ENETDOWN;
	return imw_send(eth, packet, length, port->profile->np_port);
}

static int imw_eth_recv(struct udevice *dev, int flags, uchar **packetp)
{
	struct zx_imw_eth *eth = dev_get_priv(dev_get_parent(dev));
	u8 *pkt;
	int len, ret;
	u8 q;

	if (eth->owner != dev)
		return -EAGAIN;
	ret = imw_recv(eth, &pkt, &len, &q);
	if (ret)
		return ret;
	*packetp = pkt;
	return len;
}

static int imw_eth_free_pkt(struct udevice *dev, uchar *packet, int len)
{
	struct zx_imw_eth *eth = dev_get_priv(dev_get_parent(dev));

	if (eth->owner == dev)
		imw_free_pkt(eth);
	return 0;
}

static const struct eth_ops imw_eth_ops = {
	.start = imw_eth_start,
	.send = imw_eth_send,
	.recv = imw_eth_recv,
	.free_pkt = imw_eth_free_pkt,
	.stop = imw_eth_stop,
};

static const struct udevice_id imw_parent_ids[] = {
	{ .compatible = "zte,zx279132-imw-eth" },
	{ }
};

static const struct udevice_id imw_port_ids[] = {
	{ .compatible = "zte,zx279132-imw-port" },
	{ }
};

U_BOOT_DRIVER(zx279132_imw_eth) = {
	.name = "zx279132_imw_eth",
	.id = UCLASS_NOP,
	.of_match = imw_parent_ids,
	.bind = dm_scan_fdt_dev,
	.probe = imw_parent_probe,
	.priv_auto = sizeof(struct zx_imw_eth),
};

U_BOOT_DRIVER(zx279132_imw_port) = {
	.name = "zx279132_imw_port",
	.id = UCLASS_ETH,
	.of_match = imw_port_ids,
	.bind = imw_port_bind,
	.probe = imw_port_probe,
	.ops = &imw_eth_ops,
	.priv_auto = sizeof(struct zx_imw_port),
	.plat_auto = sizeof(struct eth_pdata),
};
