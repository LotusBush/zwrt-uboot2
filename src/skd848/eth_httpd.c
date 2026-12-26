/* SPDX-License-Identifier: GPL-2.0 */
#include "hw.h"
#include "webapi.h"

static uint8_t g_mac[6];

#define IP_ADDR_1_1	0xc0a80001U /* 192.168.0.1 */
#define IP_DHCP_CLIENT	0xc0a80064U /* 192.168.0.100 */

static void process_eth_frame(int port, const uint8_t *pkt, uint32_t len);

#if defined(SOC_ZX279132)
#include "eth_zx279132_hw.h"
#else
/* SKD848 (ZX279131) PP + Switch + SMAC + GEPHY ethernet, ported from
 * zx279131-PonWrt zx279131_eth.c (immortalwrt-wen). */

/* ---------- Physical memory layout for PP (0x80000000 .. 0x9cc00000) ---------- */
#define BW_NR_PORTS		4
#define BW_BP_NORMAL_NUM	12288U
#define BW_BP_JUMBO_NUM		512U
#define BW_BP_STRIDE		0x800U
#define BW_PKT_HEADROOM		0x10U
#define BW_RX_RING_DEPTH	4096U
#define BW_TX_RING_DEPTH	1024U

/* Pool: 12800 buffers x 0x800 = 25 MiB at 0x80000000; ring area at
 * 0x81900000: RX 16*4096*16B = 1 MiB, TX0/TX1 1024*32B each, BP tables. */
#define POOL0_PA		0x80000000UL
#define POOL1_PA		(POOL0_PA + (uintptr_t)BW_BP_NORMAL_NUM * BW_BP_STRIDE)
#define RX_RINGS_PA		0x81900000UL
#define TX0_PA			0x81a00000UL
#define TX1_PA			0x81a10000UL
#define BP_TBL0_PA		0x81a20000UL
/* BP_TBL0 holds BW_BP_NORMAL_NUM (12288) uint16 entries = 0x6000 bytes,
 * 0x81a20000..0x81a25fff.  BP_TBL1 used to sit at 0x81a22000 *inside*
 * table 0: the bp1 init loop overwrote entries 4096..4607 of table 0 and
 * the PP then fetched buffer indices from the wrong table, DMA-writing
 * outside its pool (into WEB_STAGE 0x82000000) -> random upload CRC fails. */
#define BP_TBL1_PA		0x81a28000UL
#define PP_MEM_TOTAL		0x01a30000UL

/* PP register offsets */
#define PP_BP_TBL0_PA		0x00e8U
#define PP_BP_TBL1_PA		0x00ecU
#define PP_RX_RING_PA		0x00f0U
#define PP_BP_POOL0_PA		0x00f4U
#define PP_BP_POOL1_PA		0x00f8U
#define PP_BP_STRIDE_REG	0x00fcU
#define PP_INT_STAT		0x0100U
#define PP_INT_MASK		0x0104U
#define PP_CLA_CFG0		0x4048U
#define PP_CLA_CFG1		0x404cU
#define PP_CLA_CFG2		0x4050U
#define PP_CLA_EN		0x408cU
#define PP_RED_CMD		0xc014U
#define PP_RED_BUSY		0xc018U
#define PP_RED_P0		0xc01cU
#define PP_RED_P1		0xc020U
#define PP_RED_P2		0xc024U
#define PP_RED_P3		0xc028U
#define PP_RX_REL_BUSY		0xc064U
#define PP_RX_REL_CMD		0xc068U
#define PP_BMU_EN		0x10000U
#define PP_BMU_CFG0		0x10004U
#define PP_BMU_CFG1		0x10008U
#define PP_BMU_ALLOC_RES	0x1000cU
#define PP_BMU_FREE_CMD		0x10010U
#define PP_BMU_ALLOC_KICK	0x10014U
#define PP_BMU_CFG48		0x10048U
#define PP_BMU_CFG4C		0x1004cU
#define PP_BMU_LIMIT0		0x10058U
#define PP_BMU_LIMIT1		0x1005cU
#define PP_BMU_FREE_CNT0	0x10080U
#define PP_BMU_FREE_CREDIT	0x100dcU
#define PP_DMA_CFG		0x18000U
#define PP_DMA_CFG04		0x18004U
#define PP_DMA_INT_EN		0x18010U
#define PP_DMA_CFG20		0x18020U
#define PP_DMA_CFG24		0x18024U
#define PP_DMA_CFG28		0x18028U
#define PP_DMA_CFG2C		0x1802cU
#define PP_DMA_CFG30		0x18030U
#define PP_DMA_CFG34		0x18034U
#define PP_DMA_CFG3C		0x1803cU
#define PP_DMA_TX0_PA		0x18050U
#define PP_DMA_TX1_PA		0x18060U
#define PP_DMA_TX1_KICK		0x18064U
#define PP_DMA_TX1_DONE		0x18068U
#define PP_DMA_RX_CNT(q)	(0x18100U + ((q) * 4U))

/* SW register offsets */
#define SW_INT_MASK		0x00004U
#define SW_CFG48		0x00048U
#define SW_SMAC_MODE(p)		(0x00060U + ((p) * 4U))
#define SW_SIPC_CFG		0x0c000U
#define SW_SPA_CFG0		0x14000U
#define SW_SPA_CFG1		0x14004U
#define SW_SPA_CFG2		0x14008U
#define SW_BRG_EN		0x1c004U
#define SW_BRG_CFG8		0x1c008U
#define SW_BRG_CFG14		0x1c014U
#define SW_BRG_CFG1C		0x1c01cU
#define SW_BRG_CFG50		0x1c050U
#define SW_BRG_AGING		0x1c188U
#define SW_BRG_CFG1C0		0x1c1c0U
#define SW_BRG_CFG1C4		0x1c1c4U
#define SW_BRG_CFG2C0		0x1c2c0U
#define SW_BRG_CFG300		0x1c300U
#define SW_BRG_CFG304		0x1c304U
#define SW_BRG_CFG340		0x1c340U
#define SW_BRG_CFG344		0x1c344U
#define SW_BRG_CFG380		0x1c380U
#define SW_BRG_ISOLATE(p)	(0x1c3c0U + ((p) * 4U))
#define SW_BRG_CFG63C		0x1c63cU
#define SW_SQMG_RAM_CMD		0x20014U
#define SW_SQMG_RAM_STAT	0x20018U
#define SW_SQMG_RAM_D0		0x2001cU
#define SW_SQMG_RAM_D1		0x20020U
#define SW_SQMG_RAM_D2		0x20024U
#define SW_SQMG_CFG34		0x20034U
#define SW_SQMG_CFG38		0x20038U
#define SW_SQMG_CFG40		0x20040U
#define SW_SQMG_CFG44		0x20044U
#define SW_SQMG_CFG6C		0x2006cU
#define SW_SMAC_ACK_ST(p)	(0x28294U + ((p) * 4U))
#define SW_SMAC_ACK_WR(p)	(0x282a8U + ((p) * 4U))
#define SW_SMAC_HALF_MODE	0x283f0U
#define SW_SMAC_PORT(p)		(0x40000U + ((p) * 0x40000U))
#define SW_MAC_RST		0x2c0004U

#define MDIO_WDATA		0x04U
#define MDIO_RDATA		0x08U
#define MDIO_STAT		0x10U
#define MDIO_CMD		0x14U

struct pp_rx_desc {
	uint32_t w0;
	uint32_t w1;
	uint32_t w2;
	uint32_t w3;
};

struct pp_tx_desc {
	uint32_t w0;
	uint32_t w1;
	uint32_t w2;
	uint32_t w3;
	uint32_t w4;
	uint32_t w5;
	uint32_t w6;
	uint32_t w7;
};

static inline uint32_t pp_r(uint32_t off) { return mmio_r32(PP_BASE + off); }
static inline void pp_w(uint32_t off, uint32_t val) { mmio_w32(PP_BASE + off, val); }
static inline uint32_t sw_r(uint32_t off) { return mmio_r32(SW_BASE + off); }
static inline void sw_w(uint32_t off, uint32_t val) { mmio_w32(SW_BASE + off, val); }

static const uint8_t g_phy_addr[BW_NR_PORTS] = { 10, 11, 12, 13 };
static int g_phy_state[BW_NR_PORTS];
static uint32_t g_rx_idx[16];
static uint32_t g_tx1_idx;
static uint32_t g_tx1_inflight;
static uint32_t g_bmu_credit;
static uint32_t g_dbg_rxq, g_dbg_rxdrop, g_dbg_txdrop;
static uint32_t g_dbg_qcnt[8];

/* ---------- MDIO / SMAC / Switch / PP init ---------- */
static int mdio_read_reg(int addr, int reg)
{
	uint32_t i;
	mmio_w32(MDIO_BASE + MDIO_CMD, 0);
	mmio_w32(MDIO_BASE + MDIO_STAT, 0);
	mmio_w32(MDIO_BASE + MDIO_CMD,
		 0x5800U | (((uint32_t)addr & 0x1fU) << 5) | ((uint32_t)reg & 0x1fU));
	for (i = 0; i < 4000U; i++) {
		if (mmio_r32(MDIO_BASE + MDIO_STAT) & 1U)
			break;
		udelay(5);
	}
	{
		uint32_t val = mmio_r32(MDIO_BASE + MDIO_RDATA) & 0xffffU;
		mmio_w32(MDIO_BASE + MDIO_STAT, 0);
		mmio_w32(MDIO_BASE + MDIO_CMD, mmio_r32(MDIO_BASE + MDIO_CMD) & ~0x4000U);
		return (i < 4000U) ? (int)val : -1;
	}
}

static int mdio_write_reg(int addr, int reg, uint16_t val)
{
	uint32_t i;
	mmio_w32(MDIO_BASE + MDIO_CMD, 0);
	mmio_w32(MDIO_BASE + MDIO_STAT, 0);
	mmio_w32(MDIO_BASE + MDIO_WDATA, val);
	mmio_w32(MDIO_BASE + MDIO_CMD,
		 0x5400U | (((uint32_t)addr & 0x1fU) << 5) | ((uint32_t)reg & 0x1fU));
	for (i = 0; i < 4000U; i++) {
		if (mmio_r32(MDIO_BASE + MDIO_STAT) & 1U)
			break;
		udelay(5);
	}
	mmio_w32(MDIO_BASE + MDIO_STAT, 0);
	mmio_w32(MDIO_BASE + MDIO_CMD, mmio_r32(MDIO_BASE + MDIO_CMD) & ~0x4000U);
	return (i < 4000U) ? 0 : -1;
}

static void smac_reset(uint32_t mask)
{
	uint32_t v = sw_r(SW_MAC_RST);
	sw_w(SW_MAC_RST, v & ~mask);
	udelay(100);
	sw_w(SW_MAC_RST, v | mask);
	udelay(100);
}

static void smac_init_port(int p, uint32_t cfg)
{
	uint32_t base = SW_SMAC_PORT((uint32_t)p);
	uint32_t half;
	int i;

	sw_w(base + 0x000U, cfg);
	sw_w(base + 0x008U, 0x80000001U);
	sw_w(base + 0x0e0U, 0x00011200U);
	sw_w(base + 0xd00U, sw_r(base + 0xd00U) | 0x2U);
	sw_w(base + 0xd30U, sw_r(base + 0xd30U) | 0x20U);

	half = sw_r(SW_SMAC_HALF_MODE);
	if (cfg & (1U << 13))
		half &= ~(1U << p);
	else
		half |= (1U << p);
	sw_w(SW_SMAC_HALF_MODE, half);

	for (i = 0; i < 1000; i++) {
		if (sw_r(SW_SMAC_ACK_ST((uint32_t)p)) & 1U) {
			sw_w(SW_SMAC_ACK_WR((uint32_t)p), 1U);
			break;
		}
		udelay(10);
	}
}

static void smac_config_speed(int p, int speed, int duplex)
{
	uint32_t base = SW_SMAC_PORT((uint32_t)p);
	uint32_t cfg = sw_r(base);
	uint32_t old_full = cfg & (1U << 13);

	if (speed == 2) {
		cfg &= ~(1U << 15);
	} else if (speed == 1) {
		cfg |= (1U << 15) | (1U << 14);
	} else {
		cfg = (cfg & ~(1U << 14)) | (1U << 15);
	}
	if (duplex)
		cfg |= (1U << 13);
	else
		cfg &= ~(1U << 13);

	sw_w(base, cfg);
	if ((cfg & (1U << 13)) != old_full) {
		smac_reset(1U << p);
		smac_init_port(p, cfg);
	}
	sw_w(base, sw_r(base) | 0x3U);
}

static void sqmg_set_ram(uint32_t q, uint32_t type, uint32_t d0, uint32_t d1, uint32_t d2)
{
	uint32_t i;
	for (i = 0; i < 5000U; i++) {
		if (sw_r(SW_SQMG_RAM_STAT) & 1U)
			break;
		udelay(1);
	}
	sw_w(SW_SQMG_RAM_CMD, (q & 0x3fffffU) | ((type & 0x1fU) << 22) | (1U << 23));
	sw_w(SW_SQMG_RAM_D2, d2);
	sw_w(SW_SQMG_RAM_D1, d1);
	sw_w(SW_SQMG_RAM_D0, d0);
}

static void usch_write_ram(uint32_t ramid, uint32_t addr, uint32_t d0)
{
	uint32_t i;
	for (i = 0; i < 5000U; i++) {
		if (pp_r(0x1c018U) & 1U)
			break;
		udelay(1);
	}
	pp_w(0x1c014U, ((ramid & 0x1fU) << 22) | (addr & 0xfffffU));
	for (i = 0; i < 5000U; i++) {
		if (pp_r(0x1c018U) & 1U)
			break;
		udelay(1);
	}
	pp_w(0x1c01cU, d0);
}

static int bmu_alloc_bp(void)
{
	uint32_t i, v;
	if ((pp_r(PP_BMU_FREE_CNT0) & 0x3fffU) <= 0x190U)
		return -1;
	pp_w(PP_BMU_ALLOC_KICK, 1U);
	for (i = 0; i < 4000U; i++) {
		if (!(pp_r(PP_BMU_ALLOC_KICK) & 1U))
			break;
	}
	if (i < 4000U) {
		v = pp_r(PP_BMU_ALLOC_RES);
		if (v & (1U << 31)) {
			pp_w(PP_BMU_ALLOC_KICK, 0U);
			return (int)(v & 0xffffU);
		}
	}
	return -1;
}

static uint32_t g_rel0_tot, g_rel1_tot, g_bp_dupcnt;
static uint16_t g_rel_seen_rel1;  /* print once counters */

static uint32_t g_bp_last_ms[1024];
static uint16_t g_bp_last_id[1024];
static uint16_t g_bp_last_q[1024];
static uint16_t g_bp_last_idx[1024];
static uint32_t g_bp_dupcnt;
static int g_bp_ctx_q = -1, g_bp_ctx_idx = -1;

static void bmu_free_bp(uint16_t bp, int jumbo)
{
	uint32_t i;
	{
		uint32_t ms = (uint32_t)get_time_ms();
		if (bp < 12288U) {
			uint32_t h = bp & 1023U;
			uint32_t prev = g_bp_last_ms[h];
			if (prev && g_bp_last_id[h] == bp && ms - prev < 20U) {
				if (++g_bp_dupcnt <= 8) {
					char b[160];
					bsnprintf(b, sizeof(b),
					          "[SU] bp reused %ums bp=%u jmb=%d prevq=%u previ=%u q=%d i=%d\n",
					          (unsigned)(ms - prev), (unsigned)bp, jumbo,
					          (unsigned)g_bp_last_q[h], (unsigned)g_bp_last_idx[h],
					          g_bp_ctx_q, g_bp_ctx_idx);
					web_log_add(b);
				}
			}
			g_bp_last_ms[h] = ms;
			g_bp_last_id[h] = bp;
			g_bp_last_q[h] = (uint16_t)(g_bp_ctx_q < 0 ? 0 : g_bp_ctx_q);
			g_bp_last_idx[h] = (uint16_t)(g_bp_ctx_idx < 0 ? 0 : g_bp_ctx_idx);
		}
	}
	if (!g_bmu_credit) {
		for (i = 0; i < 4000U; i++) {
			g_bmu_credit = (pp_r(PP_BMU_FREE_CREDIT) >> 3) & 0x3fU;
			if (g_bmu_credit)
				break;
		}
		if (!g_bmu_credit)
			return;
	}
	g_bmu_credit--;
	pp_w(PP_BMU_FREE_CMD, (uint32_t)bp | (jumbo ? (1U << 16) : 0U));
}

static void pp_release_rx_desc(int q, uint32_t cnt, int pool_flag)
{
	uint32_t i, cmd;
	if (!cnt)
		return;
	for (i = 0; i < 5000U; i++) {
		if (!(pp_r(PP_RX_REL_BUSY) & 1U))
			break;
	}
	cmd = ((uint32_t)q & 0x7U) | ((((uint32_t)q >> 3) & 0x1U) << 14) |
	      (((uint32_t)pool_flag & 0x1U) << 3) | ((cnt & 0x3ffU) << 4);
	pp_w(PP_RX_REL_CMD, cmd);
	pp_w(PP_RX_REL_BUSY, 1U);
}

static void tx_reclaim(void)
{
	uint16_t done = (uint16_t)(pp_r(PP_DMA_TX1_DONE) & 0xffffU);
	if (done) {
		if (done <= g_tx1_inflight)
			g_tx1_inflight -= done;
		else
			g_tx1_inflight = 0;
	}
}

static void eth_tx_send(int port, const uint8_t *frame, uint32_t len);

/* Announce 192.168.0.1 -> our MAC on link-up so a static-IP host already
 * has our ARP entry and can ping / open the page without ARP retries. */
static void send_gratuitous_arp(int port)
{
	static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
	uint8_t frame[42];
	bw_memcpy(frame, bcast, 6);
	bw_memcpy(frame + 6, g_mac, 6);
	frame[12] = 0x08; frame[13] = 0x06;
	frame[14] = 0; frame[15] = 1;      /* htype = Ethernet */
	frame[16] = 0x08; frame[17] = 0x00;/* ptype = IPv4 */
	frame[18] = 6; frame[19] = 4;
	frame[20] = 0; frame[21] = 1;      /* ARP request (announcement) */
	bw_memcpy(frame + 22, g_mac, 6);
	be32_w(frame + 28, IP_ADDR_1_1);
	bw_memcpy(frame + 32, bcast, 6);
	be32_w(frame + 36, IP_ADDR_1_1);
	eth_tx_send(port, frame, sizeof(frame));
	bprintf("[ARP] gratuitous announce on LAN%d\n", port + 1);
}

static void phy_poll_once(void)
{
	int i;
	for (i = 0; i < BW_NR_PORTS; i++) {
		int st;
		mdio_read_reg(g_phy_addr[i], 0x19);
		st = mdio_read_reg(g_phy_addr[i], 0x1a);
		if (st < 0 || !(st & 0x40)) {
			if (g_phy_state[i] != -1) {
				g_phy_state[i] = -1;
				sw_w(SW_SMAC_PORT((uint32_t)i),
				     sw_r(SW_SMAC_PORT((uint32_t)i)) & ~0x3U);
			}
			continue;
		}
		{
			int key = st & 0x380;
			if (key != g_phy_state[i]) {
				int spd = (st >> 8) & 0x3;
				int dpx = (st >> 7) & 0x1;
				if (spd != 3) {
					smac_config_speed(i, spd, dpx);
					g_phy_state[i] = key;
					bprintf("[SKD848] LAN%d link up (%s %s)\n", i + 1,
						spd == 2 ? "1000M" : (spd == 1 ? "100M" : "10M"),
						dpx ? "full" : "half");
					send_gratuitous_arp(i);
				}
			} else {
				sw_w(SW_SMAC_PORT((uint32_t)i),
				     sw_r(SW_SMAC_PORT((uint32_t)i)) | 0x3U);
			}
		}
	}
}

static void zx_eth_hw_init(const uint8_t mac[6])
{
	uint32_t i, q, efuse_mode = 0;
	uint16_t *bp0 = (uint16_t *)BP_TBL0_PA;
	uint16_t *bp1 = (uint16_t *)BP_TBL1_PA;

	/* Clocks & resets (before PP init!) */
	mmio_w32(TOPCRM_BASE + 0x4cU, mmio_r32(TOPCRM_BASE + 0x4cU) | 0x7e00U);
	mmio_w32(LSP1CRPM_BASE + 0x04U, mmio_r32(LSP1CRPM_BASE + 0x04U) | 0x3U);
	mdelay(1);

	sw_w(SW_MAC_RST, 0);
	mmio_w32(PON_BASE + 0x240004U, 0);
	udelay(800);
	sw_w(SW_MAC_RST, 0xffffffffU);
	mmio_w32(PON_BASE + 0x240004U, 0xffffffffU);
	udelay(400);

	sw_w(0x20080U, 4U);
	sw_w(0x008U, 0xffffffffU);
	sw_w(0x00cU, 0x1ffU);
	pp_w(0x0128U, 0x3e00U);
	mdelay(2);
	mmio_w32(PON_BASE + 0x18U, 0U);
	udelay(1000);

	/* PP init */
	pp_w(PP_INT_MASK, 0xffffffffU);
	pp_w(0x04U, ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) |
		    ((uint32_t)mac[4] << 8) | mac[5]);
	pp_w(0x08U, ((uint32_t)mac[0] << 8) | mac[1]);

	for (i = 0; i < 8; i++) {
		static const uint32_t tpid[4] = { 0x8100, 0x9100, 0x88a8, 0x9200 };
		pp_w(0x000a0U + i * 4U, i < 4 ? tpid[i] : 0x8100U);
	}

	/* RED queue config (from zx279131_eth.c zx_pp_init) */
	for (q = 0; q < 0x108U; q++) {
		uint32_t p0 = (q < 8U) ? ((2047U << 11) | 64U) : ((3072U << 11) | 32U);
		while (!(pp_r(PP_RED_BUSY) & 1U))
			;
		pp_w(PP_RED_CMD, q);
		pp_w(PP_RED_P3, 0);
		pp_w(PP_RED_P2, 0);
		pp_w(PP_RED_P1, 0);
		pp_w(PP_RED_P0, p0);
	}
	for (q = 0; q < 0x108U; q++) {
		while (!(pp_r(PP_RED_BUSY) & 1U))
			;
		pp_w(PP_RED_CMD, 0x00800000U | q);
		pp_w(PP_RED_P3, 0);
		pp_w(PP_RED_P2, 0);
		pp_w(PP_RED_P1, 0);
		pp_w(PP_RED_P0, (512U << 13) | 32U);
	}
	for (q = 0; q < 0x100U; q++) {
		while (!(pp_r(PP_RED_BUSY) & 1U))
			;
		pp_w(PP_RED_CMD, 0x01000000U | q);
		pp_w(PP_RED_P3, 0x00000020U);
		pp_w(PP_RED_P2, 0x00100200U);
		pp_w(PP_RED_P1, 0x0100ff80U);
		pp_w(PP_RED_P0, 0xff803fffU);
	}
	for (q = 0; q < 9U; q++) {
		while (!(pp_r(PP_RED_BUSY) & 1U))
			;
		pp_w(PP_RED_CMD, 0x01800000U | q);
		pp_w(PP_RED_P3, 0);
		pp_w(PP_RED_P2, 0);
		pp_w(PP_RED_P1, 0);
		pp_w(PP_RED_P0, (3072U << 12) | 64U);
	}
	pp_w(0x0c040U, 0x000003ffU);
	pp_w(0x0c070U, 0x00001fffU);
	pp_w(0x0c074U, (0x3fffU << 15) | 0x1fffU);
	pp_w(0x0c004U, 0x0000001eU);
	pp_w(0x0c060U, 0x00000007U);
	pp_w(0xc004U, 8U);
	pp_w(0xc060U, 7U);

	pp_w(PP_CLA_CFG0, 0x00037892U);
	pp_w(PP_CLA_CFG1, 0x2U);
	pp_w(PP_CLA_CFG2, 0x7fff479eU);
	pp_w(PP_CLA_EN, 0x1U);
	pp_w(0x04134U, 0xe0000000U);
	pp_w(0x04488U, 0x7fff7fffU);

	pp_w(0x08044U, 0x00fac688U);
	pp_w(0x08040U, 0x00fac688U);
	pp_w(0x08048U, 0x0ee6b280U);
	pp_w(0x08000U, pp_r(0x08000U) | 0x1U);
	pp_w(0x14004U, pp_r(0x14004U) & ~0x1U);

	pp_w(0x1c028U, 0x00001869U);
	pp_w(0x1c024U, 0x00000014U);
	pp_w(0x1c004U, 0x05f5e100U);
	for (i = 0; i < 32U; i++) {
		pp_w(0x1c380U + i * 4U, 0x000000ffU);
		usch_write_ram(5, i, 0x000fffffU);
		usch_write_ram(6, i, 0x000fffffU);
		usch_write_ram(0, i, 0);
		usch_write_ram(7, i, 0);
	}
	for (i = 0; i < 128U; i++)
		usch_write_ram(8, i, 0x00000100U);
	for (q = 0; q < 256U; q++) {
		usch_write_ram(1, q, 0x00000100U);
		usch_write_ram(2, q, 0x000fffffU);
		usch_write_ram(3, q, 0x000fffffU);
	}
	pp_w(0x1c000U, 0x00000046U);

	/* UOPC / PP_PM */
	pp_w(0x20000U, (pp_r(0x20000U) & ~0x7U) | 0x4U);
	pp_w(0x2004cU, 0x00000006U);
	pp_w(0x200b4U, 0x00000041U);
	pp_w(0x2c054U, 1U);
	pp_w(0x2c058U, 2U);
	pp_w(0x2c05cU, 3U);

	/* Prepare PP memory pools and descriptor rings */
	pp_w(PP_BMU_EN, 0U);
	pp_w(PP_BMU_CFG0, 0x0104c040U);
	pp_w(PP_BMU_CFG1, 0x0104c040U);
	pp_w(PP_BMU_LIMIT0, 0x017fU);
	pp_w(PP_BMU_LIMIT1, 0x000fU);

	for (i = 0; i < BW_BP_NORMAL_NUM; i++)
		bp0[i] = (uint16_t)(((i & 0xffU) << 8) | ((i >> 8) & 0xffU));
	for (i = 0; i < BW_BP_JUMBO_NUM; i++)
		bp1[i] = (uint16_t)(((i & 0xffU) << 8) | ((i >> 8) & 0xffU));

	bw_memset((void *)RX_RINGS_PA, 0,
		  16U * BW_RX_RING_DEPTH * sizeof(struct pp_rx_desc));
	bw_memset((void *)TX0_PA, 0, BW_TX_RING_DEPTH * sizeof(struct pp_tx_desc));
	bw_memset((void *)TX1_PA, 0, BW_TX_RING_DEPTH * sizeof(struct pp_tx_desc));

	dcache_clean_inval_range((void *)POOL0_PA, PP_MEM_TOTAL);

	pp_w(PP_BP_TBL0_PA, (uint32_t)BP_TBL0_PA);
	pp_w(PP_BP_TBL1_PA, (uint32_t)BP_TBL1_PA);
	pp_w(PP_BP_POOL0_PA, (uint32_t)POOL0_PA);
	pp_w(PP_BP_POOL1_PA, (uint32_t)POOL1_PA);
	pp_w(PP_BP_STRIDE_REG, (BW_BP_STRIDE << 16) | BW_BP_STRIDE);
	pp_w(PP_RX_RING_PA, (uint32_t)RX_RINGS_PA);

	pp_w(PP_BMU_CFG48, (uint32_t)BW_BP_NORMAL_NUM << 16);
	pp_w(PP_BMU_CFG4C, (uint32_t)BW_BP_JUMBO_NUM << 16);
	pp_w(PP_BMU_ALLOC_KICK, 0U);

	pp_w(PP_DMA_CFG, 0x003f6564U);
	pp_w(PP_DMA_CFG04, 0x7fU);
	pp_w(PP_DMA_INT_EN, 0xffffffffU);
	pp_w(PP_DMA_CFG28, 1U);
	pp_w(PP_DMA_CFG2C, 1U);
	pp_w(PP_DMA_CFG30, 0x4e20U);
	pp_w(PP_DMA_CFG34, 0x80U);
	pp_w(PP_DMA_CFG20, 0x40U);
	pp_w(PP_DMA_CFG24, 0x40U);
	pp_w(PP_DMA_CFG3C, 0x00400040U);
	pp_w(PP_DMA_TX0_PA, (uint32_t)TX0_PA);
	pp_w(PP_DMA_TX1_PA, (uint32_t)TX1_PA);

	for (q = 0; q < 16U; q++)
		g_rx_idx[q] = 0;
	g_tx1_idx = 0;
	g_tx1_inflight = 0;
	g_bmu_credit = 0;
	pp_w(PP_BMU_EN, 1U);

	/* Switch & SMAC & GEPHY init */
	sw_w(SW_SPA_CFG0, 0xffffffffU);
	sw_w(SW_SPA_CFG1, 0xffffffffU);
	sw_w(SW_SPA_CFG2, 0xffffffffU);
	sw_w(0x14008U, 0x0000007dU);
	sw_w(0x14898U, 0xfffffdffU);
	sw_w(0x1489cU, 0xffffffffU);
	sw_w(0x148a0U, 0x000003fdU);
	sw_w(0x14020U, 0U);
	sw_w(0x1402cU, 0x00fac688U);
	sw_w(0x14030U, 0x00fac688U);
	sw_w(0x14034U, 0U);
	sw_w(0x14038U, 0x00fac688U);
	sw_w(0x1403cU, 0U);
	sw_w(0x14040U, 0U);
	sw_w(0x14044U, 0U);
	for (i = 0; i < 9U; i++)
		sw_w(0x140d0U + i * 4U, 0);
	for (i = 0; i < 9U; i++) {
		uint32_t base = 0x1411cU + i * 16U;
		sw_w(base + 0x0U, 0x55555555U);
		sw_w(base + 0x4U, 0x55555555U);
		sw_w(base + 0x8U, 0x55555515U);
		sw_w(base + 0xcU, 0x10041545U);
	}
	sw_w(0x1477cU, 0x55555555U);
	sw_w(0x14780U, 0x55555555U);
	sw_w(0x14784U, 0x55555515U);
	sw_w(0x14788U, 0x10041505U);

	sw_w(SW_BRG_EN, 0x002003ffU);
	sw_w(SW_BRG_CFG340, 0x3d5ff7ffU);
	sw_w(SW_BRG_CFG344, 0x0000001eU);
	sw_w(SW_BRG_CFG380, 0x0000031fU);
	sw_w(SW_BRG_CFG63C, 0xaaaaaaaaU);
	sw_w(SW_BRG_CFG1C0, 0x000000ffU);
	sw_w(SW_BRG_CFG1C4, 0x00055555U);
	sw_w(SW_BRG_AGING, 0x000bf874U);
	sw_w(SW_BRG_CFG2C0, 0xfffffcfeU);
	sw_w(SW_BRG_CFG300, 0x00ffffffU);
	sw_w(SW_BRG_CFG304, 0xffffffffU);
	sw_w(SW_BRG_CFG50, 0xffffffffU);
	sw_w(SW_BRG_CFG14, 0x01000000U);
	sw_w(SW_BRG_CFG1C, 0x00078001U);
	sw_w(SW_BRG_CFG8, 0x00260000U);

	sw_w(SW_BRG_ISOLATE(0), 0x31eU);
	for (i = 1; i <= BW_NR_PORTS; i++)
		sw_w(SW_BRG_ISOLATE(i), 0x001U);
	sw_w(SW_BRG_ISOLATE(7), 0x001U);
	sw_w(SW_BRG_ISOLATE(8), 0x001U);
	sw_w(SW_BRG_ISOLATE(9), 0x001U);

	/* SDET & SADM */
	sw_w(0x04000U, 0x3000000cU);
	sw_w(0x04250U, 0x30003000U);
	sw_w(0x04254U, 0x30003000U);
	for (i = 0; i < 7U; i++)
		sw_w(0x04200U + i * 4U, 0x01ff05ffU);
	sw_w(0x18000U, sw_r(0x18000U) | 0x21U);
	sw_w(0x1800cU, 0x0ee6b280U);

	/* SQMG */
	sw_w(0x2002cU, sw_r(0x2002cU) & ~0x1U);
	sw_w(0x20030U, 0x00000060U);
	sw_w(SW_SQMG_CFG34, 1U);
	sw_w(SW_SQMG_CFG38, 1U);
	sw_w(0x2003cU, 0U);
	sw_w(SW_SQMG_CFG40, 0x800U);
	sw_w(SW_SQMG_CFG44, 0x800U);
	sw_w(0x20048U, 0U);
	sw_w(0x2004cU, 0x780U);
	sw_w(0x20060U, 0x780U);
	sw_w(0x20064U, 0x780U);
	sw_w(0x20068U, 0U);
	sw_w(SW_SQMG_CFG6C, 0xbb8U);
	for (i = 0; i < 10U; i++) {
		int prio;
		for (prio = 0; prio < 8; prio++) {
			uint32_t qq = (uint32_t)(i * 8 + prio);
			uint32_t inram = 0, outram = 0;
			if ((i >= 1 && i <= 4) || i == 7) {
				inram = 0x40U | (0x780U << 13);
				outram = 0xbb8U;
			} else if (i >= 8) {
				inram = 0x40U | (0x400U << 13);
				outram = 0x400U;
			}
			sqmg_set_ram(qq, 2, inram, 0, 0);
			sqmg_set_ram(qq, 0, outram, 0, 0);
		}
	}
	sw_w(0x20078U, 0x7fU);

	/* SSCH */
	sw_w(0x24024U, 0x18U);
	sw_w(0x24028U, 0x400U);
	sw_w(0x24000U, (sw_r(0x24000U) & ~0x3U) | (1U << 12) | (1U << 1));

	sw_w(SW_SIPC_CFG, 0x20000031U);
	sw_w(SW_INT_MASK, 0xffffffffU);
	sw_w(SW_CFG48, 0U);
	sw_w(0x230U, 0x800U);
	sw_w(0x38034U, (sw_r(0x38034U) & 0x3U) | 0x4U);

	/* DPA */
	sw_w(0x30020U, 0);
	sw_w(0x30080U, 0);
	sw_w(0x30084U, 0);
	sw_w(0x30000U, 0xffffffffU);
	sw_w(0x30004U, 0xffffffffU);
	sw_w(0x30008U, 0x0000007fU);

	sw_w(SW_SMAC_HALF_MODE, 0U);
	for (i = 0; i < 7U; i++) {
		sw_w(SW_SMAC_PORT(i) + 0x10cU, 0xffffffffU);
		sw_w(SW_SMAC_PORT(i) + 0x110U, 0xffffffffU);
	}
	for (i = 0; i < BW_NR_PORTS; i++) {
		uint32_t m = sw_r(SW_SMAC_MODE(i));
		sw_w(SW_SMAC_MODE(i), (m & 0xfc7fffffU) | 0x00800000U);
		smac_reset(1U << i);
		smac_init_port((int)i, 0x0070e203U);
		sw_w(SW_SMAC_PORT(i), sw_r(SW_SMAC_PORT(i)) & ~0x3U);
		g_phy_state[i] = -1;
	}

	mmio_w32(EFUSE_BASE, 1U);
	efuse_mode = (mmio_r32(EFUSE_BASE + 0x21cU) >> 24) & 0x3U;
	for (i = 0; i < BW_NR_PORTS; i++) {
		int bmcr;
		mdio_write_reg(g_phy_addr[i], 0x10, 0xb640U);
		mdio_write_reg(g_phy_addr[i], 0x11,
			       (efuse_mode == 1U || efuse_mode == 2U) ? 0x1cU : 0x18U);
		mdio_write_reg(g_phy_addr[i], 0x18, 0x0005U);
		mdio_read_reg(g_phy_addr[i], 0x19);
		bmcr = mdio_read_reg(g_phy_addr[i], 0x00);
		if (bmcr >= 0)
			mdio_write_reg(g_phy_addr[i], 0x00,
				       (uint16_t)(((uint32_t)bmcr & ~0x0800U) | 0x1200U));
	}
	phy_poll_once();
}

static void eth_tx_port(int port, const uint8_t *frame, uint32_t len)
{
	uint32_t pad_len = (len < 64U) ? 64U : len;
	int bp, tries = 0;
	uint8_t *dst;
	struct pp_tx_desc *d;

	if (len > 2000U || port < 0 || port >= BW_NR_PORTS) {
		g_dbg_txdrop++;
		return;
	}

	/* Same wait as sg350h/g7615: TX must never silently drop an ACK or
	 * response. Dropping the HTTP reply left the browser retrying the same
	 * chunk forever (CONN stuck got=1048576 rs=1 sn-su=124). */
	while (g_tx1_inflight >= 64U && tries++ < 50000) {
		tx_reclaim();
		if (g_tx1_inflight >= 64U)
			udelay(5);
	}
	tx_reclaim();
	if (g_tx1_inflight >= 120U) {
		g_dbg_txdrop++;
		return;
	}

	bp = bmu_alloc_bp();
	if (bp < 0 || (uint32_t)bp >= BW_BP_NORMAL_NUM) {
		g_dbg_txdrop++;
		return;
	}

	dst = (uint8_t *)(POOL0_PA + (uintptr_t)bp * BW_BP_STRIDE + BW_PKT_HEADROOM);
	bw_memcpy(dst, frame, len);
	if (pad_len > len)
		bw_memset(dst + len, 0, pad_len - len);

	dcache_clean_inval_range((void *)(POOL0_PA + (uintptr_t)bp * BW_BP_STRIDE),
				 (BW_PKT_HEADROOM + pad_len + 63U) & ~63U);

	d = &((struct pp_tx_desc *)TX1_PA)[g_tx1_idx];
	g_tx1_idx = (g_tx1_idx + 1U) & (BW_TX_RING_DEPTH - 1U);

	d->w0 = 0x8000U;
	d->w1 = 0xa0000000U;
	d->w2 = ((uint32_t)bp << 16);
	d->w3 = 0x20000001U |
		(((uint32_t)(port + 1) & 0x1fU) << 2) |
		((BW_PKT_HEADROOM & 0x3fU) << 9) |
		((pad_len & 0x3fffU) << 15);
	d->w4 = 1U;
	d->w5 = 0U;
	d->w6 = 4U;
	d->w7 = 0U;
	dcache_clean_inval_range(d, sizeof(*d));

	pp_w(PP_DMA_TX1_KICK, 1U);
	g_tx1_inflight++;
	g_eth_tx_cnt++;
}

static void eth_tx_send(int port, const uint8_t *frame, uint32_t len)
{
	if (port >= 0 && port < BW_NR_PORTS) {
		eth_tx_port(port, frame, len);
		return;
	}
	{
		int p, any = 0;
		for (p = 0; p < BW_NR_PORTS; p++) {
			if (g_phy_state[p] != -1) {
				eth_tx_port(p, frame, len);
				any = 1;
			}
		}
		if (!any) {
			for (p = 0; p < BW_NR_PORTS; p++)
				eth_tx_port(p, frame, len);
		}
	}
}
#endif /* !SOC_ZX279132 */

/* ---------- Checksums & Network Helpers ---------- */
static uint16_t ip_csum(const void *data, size_t len)
{
	const uint8_t *p = (const uint8_t *)data;
	uint32_t sum = 0;
	while (len >= 2) {
		sum += ((uint32_t)p[0] << 8) | p[1];
		p += 2;
		len -= 2;
	}
	if (len)
		sum += (uint32_t)p[0] << 8;
	while (sum >> 16)
		sum = (sum & 0xffffU) + (sum >> 16);
	return (uint16_t)(~sum & 0xffffU);
}

static uint16_t l4_csum(uint32_t src_ip, uint32_t dst_ip, uint8_t proto,
			const void *l4, size_t len)
{
	uint32_t sum = 0;
	const uint8_t *p = (const uint8_t *)l4;
	sum += (src_ip >> 16) & 0xffffU;
	sum += src_ip & 0xffffU;
	sum += (dst_ip >> 16) & 0xffffU;
	sum += dst_ip & 0xffffU;
	sum += proto;
	sum += (uint32_t)len;
	while (len >= 2) {
		sum += ((uint32_t)p[0] << 8) | p[1];
		p += 2;
		len -= 2;
	}
	if (len)
		sum += (uint32_t)p[0] << 8;
	while (sum >> 16)
		sum = (sum & 0xffffU) + (sum >> 16);
	return (uint16_t)(~sum & 0xffffU);
}

static int is_our_ip(uint32_t ip)
{
	return ip == IP_ADDR_1_1;
}

static uint16_t g_ip_id = 1;

static void send_ipv4_pkt(int port, const uint8_t dst_mac[6], uint32_t src_ip,
			  uint32_t dst_ip, uint8_t proto,
			  const uint8_t *l4, uint32_t l4_len)
{
	static uint8_t tx_frm[1600];
	uint32_t tot = 20U + l4_len;
	uint8_t *ip = tx_frm + 14;
	uint16_t csum;

	if (14U + tot > sizeof(tx_frm))
		return;

	bw_memcpy(tx_frm, dst_mac, 6);
	bw_memcpy(tx_frm + 6, g_mac, 6);
	tx_frm[12] = 0x08;
	tx_frm[13] = 0x00;

	bw_memset(ip, 0, 20);
	ip[0] = 0x45;
	ip[2] = (uint8_t)(tot >> 8);
	ip[3] = (uint8_t)tot;
	ip[4] = (uint8_t)(g_ip_id >> 8);
	ip[5] = (uint8_t)g_ip_id;
	g_ip_id++;
	ip[6] = 0x40;
	ip[8] = 64;
	ip[9] = proto;
	be32_w(ip + 12, src_ip);
	be32_w(ip + 16, dst_ip);
	csum = ip_csum(ip, 20);
	ip[10] = (uint8_t)(csum >> 8);
	ip[11] = (uint8_t)csum;

	bw_memcpy(ip + 20, l4, l4_len);
	eth_tx_send(port, tx_frm, 14U + tot);
}

/* ---------- ARP / ICMP / DHCP ---------- */
__attribute__((noinline))
static void handle_arp(int port, const uint8_t *pkt, uint32_t len)
{
	const uint8_t *arp = pkt + 14;
	uint32_t tpa, spa;
	uint8_t reply[42];

	if (len < 42U)
		return;
	if (be16_r(arp + 0) != 1 || be16_r(arp + 2) != 0x0800 ||
	    arp[4] != 6 || arp[5] != 4 || be16_r(arp + 6) != 1)
		return;
	tpa = be32_r(arp + 24);
	spa = be32_r(arp + 14);
	if (!is_our_ip(tpa))
		return;

	bw_memcpy(reply, arp + 8, 6);
	bw_memcpy(reply + 6, g_mac, 6);
	reply[12] = 0x08; reply[13] = 0x06;
	bw_memcpy(reply + 14, arp, 8);
	reply[20] = 0x00; reply[21] = 0x02; /* reply */
	bw_memcpy(reply + 22, g_mac, 6);
	be32_w(reply + 28, tpa);
	bw_memcpy(reply + 32, arp + 8, 6);
	be32_w(reply + 38, spa);

	eth_tx_send(port, reply, sizeof(reply));
}

static void handle_icmp(int port, const uint8_t *eth_src, uint32_t src_ip,
			uint32_t dst_ip, const uint8_t *icmp, uint32_t icmp_len)
{
	static uint8_t buf[1520];
	uint16_t csum;
	if (icmp_len < 8 || icmp_len > sizeof(buf) || icmp[0] != 8 || icmp[1] != 0)
		return;
	bw_memcpy(buf, icmp, icmp_len);
	buf[0] = 0; /* Echo Reply */
	buf[2] = 0;
	buf[3] = 0;
	csum = ip_csum(buf, icmp_len);
	buf[2] = (uint8_t)(csum >> 8);
	buf[3] = (uint8_t)csum;
	send_ipv4_pkt(port, eth_src, dst_ip, src_ip, 1, buf, icmp_len);
}

__attribute__((noinline))
static void handle_dhcp(int port, const uint8_t *udp, uint32_t udp_len)
{
	static uint8_t resp[360];
	const uint8_t *bootp;
	uint32_t bootp_len, off = 240, opt_off;
	uint8_t msg_type = 0, out_type;
	uint8_t *d;
	uint16_t flags;
	uint16_t csum;
	static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

	if (udp_len < 8U + 244U)
		return;
	bootp = udp + 8;
	bootp_len = udp_len - 8U;
	if (bootp[0] != 1 || be32_r(bootp + 236) != 0x63825363U)
		return;

	while (off < bootp_len) {
		uint8_t code = bootp[off++];
		uint8_t olen;
		if (code == 0xff)
			break;
		if (code == 0x00)
			continue;
		if (off >= bootp_len)
			break;
		olen = bootp[off++];
		if (off + olen > bootp_len)
			break;
		if (code == 53 && olen >= 1)
			msg_type = bootp[off];
		off += olen;
	}

	if (msg_type == 1)
		out_type = 2; /* DHCPOFFER */
	else if (msg_type == 3)
		out_type = 5; /* DHCPACK */
	else
		return;

	flags = (uint16_t)((bootp[10] << 8) | bootp[11]);
	bw_memset(resp, 0, sizeof(resp));
	d = resp + 8;
	d[0] = 2; /* BOOTREPLY */
	d[1] = 1;
	d[2] = 6;
	bw_memcpy(d + 4, bootp + 4, 4); /* xid */
	be32_w(d + 16, IP_DHCP_CLIENT); /* yiaddr = 192.168.1.100 */
	be32_w(d + 20, IP_ADDR_1_1);    /* siaddr */
	bw_memcpy(d + 28, bootp + 28, 16); /* chaddr */
	be32_w(d + 236, 0x63825363U);

	opt_off = 240;
	d[opt_off++] = 53; d[opt_off++] = 1; d[opt_off++] = out_type;
	d[opt_off++] = 54; d[opt_off++] = 4; be32_w(d + opt_off, IP_ADDR_1_1); opt_off += 4;
	d[opt_off++] = 1;  d[opt_off++] = 4; be32_w(d + opt_off, 0xffffff00U); opt_off += 4;
	d[opt_off++] = 3;  d[opt_off++] = 4; be32_w(d + opt_off, IP_ADDR_1_1); opt_off += 4;
	d[opt_off++] = 51; d[opt_off++] = 4; be32_w(d + opt_off, 3600U); opt_off += 4;
	d[opt_off++] = 255;

	{
		uint32_t tot_udp = 8U + opt_off;
		if (tot_udp < 308U)
			tot_udp = 308U;
		resp[0] = 0; resp[1] = 67;
		resp[2] = 0; resp[3] = 68;
		resp[4] = (uint8_t)(tot_udp >> 8);
		resp[5] = (uint8_t)tot_udp;
		csum = l4_csum(IP_ADDR_1_1, 0xffffffffU, 17, resp, tot_udp);
		resp[6] = (uint8_t)(csum >> 8);
		resp[7] = (uint8_t)csum;
		/* RFC 2131: unicast to chaddr unless client set broadcast flag */
		send_ipv4_pkt(port, (flags & 0x8000U) ? bcast : (bootp + 28),
		              IP_ADDR_1_1, 0xffffffffU, 17, resp, tot_udp);
	}
}

/* ---------- Streaming TCP / HTTP Server ---------- */
#define TCP_SLOTS		4
#define TCP_MSS			1440U
#define TCP_RX_WND		32768U
#define TCP_FIN_F		0x01U
#define TCP_SYN_F		0x02U
#define TCP_RST_F		0x04U
#define TCP_PSH_F		0x08U
#define TCP_ACK_F		0x10U

enum tcp_st {
	TS_FREE = 0,
	TS_SYN_RCVD,
	TS_ESTAB,
	TS_FIN_WAIT,
};

struct tcp_conn {
	enum tcp_st state;
	uint32_t local_ip;
	uint32_t remote_ip;
	uint16_t local_port;
	uint16_t remote_port;
	int out_port;
	uint8_t remote_mac[6];

	uint32_t iss;
	uint32_t snd_una;
	uint32_t snd_nxt;
	uint32_t rcv_nxt;
	uint32_t peer_wnd;
	uint64_t last_tx_ms;
	uint64_t last_act_ms;

	/* HTTP Request state */
	uint8_t rx_hdr[4096];
	uint32_t rx_hdr_len;
	int rx_hdr_done;
	int rx_is_upload;
	uint32_t rx_content_len;
	uint32_t rx_body_got;
	uint32_t rx_ooo;          /* out-of-order/duplicate data segments */
	uint32_t rx_dup;          /* retransmitted (seq < rcv_nxt) */
	uint32_t rx_fut;          /* future out-of-order (seq > rcv_nxt) */
	uint32_t rx_segs;         /* data segments accepted in this request */
	uint32_t rx_bytes;        /* payload bytes accepted */
	uint32_t rx_first_seq, rx_last_seq;   /* seq of first/last body segment */
	uint32_t rx_sum;          /* payload bytes counted only by tcp_accept_data */
	struct { uint32_t seq; uint16_t len; uint8_t data[1500]; } ooo[8];
	uint8_t ooo_cnt;

	/* HTTP Response state */
	char resp_hdr[384];
	uint32_t resp_hdr_len;
	const uint8_t *resp_body;
	uint32_t resp_body_len;
	int resp_bkp_mtd;     /* >= 0 if streaming mtd backup */
	int resp_is_bkp;      /* this response is a backup download */
	uint32_t resp_total_len;
	int resp_active;
	int pending_reboot;
	int dispatch_pending;   /* request ready while network pump was active */
};

static struct tcp_conn g_conns[TCP_SLOTS];
static uint32_t g_iss_seed = 0x13572468U;
static volatile int g_reboot_requested;
static uint64_t g_reboot_at_ms;

/* 128 KiB cache for streaming MTD backups (supports all mtd0..mtd12) */
#define MAX_MTD_PARTS		13U
static uint8_t g_bkp_blk_buf[NAND_BLOCK_SIZE];
static int g_bkp_cached_mtd = -1;
static uint32_t g_bkp_cached_lidx = 0xffffffffU;
static uint16_t g_bkp_good_pool[NAND_TOTAL_BLOCKS];
static uint16_t g_bkp_good_cnt[MAX_MTD_PARTS];
static uint8_t g_bkp_map_ready[MAX_MTD_PARTS];

static uint32_t prepare_mtd_backup_map(int mtd_idx)
{
	uint32_t cnt = 0, start_blk, nr_blks, i, good;
	const struct mtd_info_entry *tbl = get_mtd_table(&cnt);

	if (mtd_idx < 0 || (uint32_t)mtd_idx >= cnt || (uint32_t)mtd_idx >= MAX_MTD_PARTS)
		return 0;

	start_blk = tbl[mtd_idx].offset / NAND_BLOCK_SIZE;
	nr_blks = tbl[mtd_idx].size / NAND_BLOCK_SIZE;
	if (nr_blks == 0U || start_blk + nr_blks > NAND_TOTAL_BLOCKS)
		return 0;

	if (!g_bkp_map_ready[mtd_idx]) {
		good = 0U;
		for (i = 0U; i < nr_blks; i++) {
			if (!nand_block_is_bad(start_blk + i))
				g_bkp_good_pool[start_blk + good++] = (uint16_t)(start_blk + i);
		}
		g_bkp_good_cnt[mtd_idx] = (uint16_t)good;
		g_bkp_map_ready[mtd_idx] = 1U;
	}
	return (uint32_t)g_bkp_good_cnt[mtd_idx] * NAND_BLOCK_SIZE;
}

uint32_t web_prepare_mtd_backup(int mtd_idx)
{
	return prepare_mtd_backup_map(mtd_idx);
}

static void read_mtd_backup_slice(int mtd_idx, uint32_t off, uint8_t *dst, uint32_t len)
{
	uint32_t cnt = 0, start_blk = 0, done = 0;
	const struct mtd_info_entry *tbl = get_mtd_table(&cnt);

	if (mtd_idx < 0 || (uint32_t)mtd_idx >= cnt || (uint32_t)mtd_idx >= MAX_MTD_PARTS ||
	    !g_bkp_map_ready[mtd_idx]) {
		bw_memset(dst, 0xff, len);
		return;
	}
	start_blk = tbl[mtd_idx].offset / NAND_BLOCK_SIZE;

	while (done < len) {
		uint32_t lidx = (off + done) / NAND_BLOCK_SIZE;
		uint32_t in_blk = (off + done) % NAND_BLOCK_SIZE;
		uint32_t take = NAND_BLOCK_SIZE - in_blk;
		if (take > len - done)
			take = len - done;

		if (lidx >= g_bkp_good_cnt[mtd_idx]) {
			bw_memset(dst + done, 0xff, take);
			done += take;
			continue;
		}

		if (g_bkp_cached_mtd != mtd_idx || g_bkp_cached_lidx != lidx) {
			uint32_t phys_blk = g_bkp_good_pool[start_blk + lidx];
			uint32_t p;
			for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
				if (nand_read_page(phys_blk, p,
						   g_bkp_blk_buf + p * NAND_PAGE_SIZE) != 0)
					bw_memset(g_bkp_blk_buf + p * NAND_PAGE_SIZE,
						  0xff, NAND_PAGE_SIZE);
			}
			g_bkp_cached_mtd = mtd_idx;
			g_bkp_cached_lidx = lidx;
		}
		bw_memcpy(dst + done, g_bkp_blk_buf + in_blk, take);
		done += take;
	}
}

static void tcp_send_seg(struct tcp_conn *c, uint8_t flags, uint32_t seq,
			 const uint8_t *data, uint32_t dlen)
{
	static uint8_t seg[24 + TCP_MSS];
	uint32_t hlen = 20U, tot;
	uint16_t csum;
	uint32_t wnd = TCP_RX_WND;

	if (dlen > TCP_MSS)
		return;

	/* Advertise our MSS in the SYN-ACK: without the option the peer assumes
	 * the RFC default of 536 bytes, which splits every 1 MiB upload chunk
	 * into ~1960 tiny segments instead of ~730. */
	bw_memset(seg, 0, 24);
	seg[0] = (uint8_t)(c->local_port >> 8);
	seg[1] = (uint8_t)c->local_port;
	seg[2] = (uint8_t)(c->remote_port >> 8);
	seg[3] = (uint8_t)c->remote_port;
	be32_w(seg + 4, seq);
	be32_w(seg + 8, (flags & TCP_ACK_F) ? c->rcv_nxt : 0U);
	if (flags & TCP_SYN_F) {
		seg[12] = 0x60; /* 24 byte header with MSS option */
		seg[20] = 0x02; seg[21] = 0x04;
		seg[22] = (uint8_t)(TCP_MSS >> 8);
		seg[23] = (uint8_t)TCP_MSS;
		hlen = 24U;
	} else {
		seg[12] = 0x50; /* 20 byte header */
	}
	seg[13] = flags;
	if (c->rx_is_upload && c->rx_body_got < c->rx_content_len) {
		uint32_t left = c->rx_content_len - c->rx_body_got;
		if (left < wnd)
			wnd = (left < 16384U) ? 16384U : left;
	}
	seg[14] = (uint8_t)(wnd >> 8);
	seg[15] = (uint8_t)wnd;

	tot = hlen + dlen;
	if (dlen)
		bw_memcpy(seg + hlen, data, dlen);

	csum = l4_csum(c->local_ip, c->remote_ip, 6, seg, tot);
	seg[16] = (uint8_t)(csum >> 8);
	seg[17] = (uint8_t)csum;

	send_ipv4_pkt(c->out_port, c->remote_mac, c->local_ip, c->remote_ip, 6, seg, tot);
}

static void tcp_send_rst(int port, const uint8_t dst_mac[6], uint32_t src_ip,
			 uint32_t dst_ip, uint16_t src_port, uint16_t dst_port,
			 uint32_t seq, uint32_t ack, uint8_t in_flags)
{
	struct tcp_conn tmp;
	bw_memset(&tmp, 0, sizeof(tmp));
	tmp.out_port = port;
	bw_memcpy(tmp.remote_mac, dst_mac, 6);
	tmp.local_ip = src_ip;
	tmp.remote_ip = dst_ip;
	tmp.local_port = src_port;
	tmp.remote_port = dst_port;
	if (in_flags & TCP_ACK_F) {
		tcp_send_seg(&tmp, TCP_RST_F, ack, NULL, 0);
	} else {
		tmp.rcv_nxt = seq + 1U;
		tcp_send_seg(&tmp, TCP_RST_F | TCP_ACK_F, 0, NULL, 0);
	}
}

static void tcp_pump_tx(struct tcp_conn *c)
{
	uint64_t now = get_time_ms();
	uint32_t base_seq = c->iss + 1U;
	uint32_t max_in_flight = 6U * TCP_MSS;
	uint32_t wnd = c->peer_wnd ? c->peer_wnd : TCP_MSS;

	if (!c->resp_active)
		return;
	if (wnd < max_in_flight)
		max_in_flight = wnd;

	if ((int32_t)(c->snd_nxt - c->snd_una) > 0 &&
	    now > c->last_tx_ms && (now - c->last_tx_ms) > 250ULL) {
		/* Retransmit from snd_una */
		c->snd_nxt = c->snd_una;
	}

	while ((c->snd_nxt - c->snd_una) < max_in_flight) {
		uint32_t off = c->snd_nxt - base_seq;
		if (off < c->resp_total_len) {
			static uint8_t pkt_buf[TCP_MSS];
			uint32_t chunk = c->resp_total_len - off;
			uint32_t copied = 0;
			if (chunk > TCP_MSS)
				chunk = TCP_MSS;

			while (copied < chunk) {
				uint32_t cur = off + copied;
				uint32_t take = chunk - copied;
				if (cur < c->resp_hdr_len) {
					if (take > c->resp_hdr_len - cur)
						take = c->resp_hdr_len - cur;
					bw_memcpy(pkt_buf + copied, c->resp_hdr + cur, take);
				} else {
					uint32_t boff = cur - c->resp_hdr_len;
					if (c->resp_bkp_mtd >= 0) {
						read_mtd_backup_slice(c->resp_bkp_mtd, boff,
								      pkt_buf + copied, take);
					} else {
						bw_memcpy(pkt_buf + copied,
							  c->resp_body + boff, take);
					}
				}
				copied += take;
			}
			{
				uint8_t fl = TCP_ACK_F;
				if (off + chunk >= c->resp_total_len)
					fl |= TCP_PSH_F | TCP_FIN_F;
				tcp_send_seg(c, fl, c->snd_nxt, pkt_buf, chunk);
				c->snd_nxt += chunk;
				if (fl & TCP_FIN_F) {
					c->snd_nxt += 1U;
					c->state = TS_FIN_WAIT;
				}
				c->last_tx_ms = now;
			}
			if (c->state == TS_FIN_WAIT)
				break;
		} else {
			break;
		}
	}
}

static void start_http_resp(struct tcp_conn *c, int code, const char *ctype,
			    const char *extra_hdr, const uint8_t *body,
			    uint32_t body_len, int bkp_mtd)
{
	c->resp_hdr_len = (uint32_t)bsnprintf(
		c->resp_hdr, sizeof(c->resp_hdr),
		"HTTP/1.1 %d OK\r\n"
		"Content-Type: %s\r\n"
		"Content-Length: %u\r\n"
		"Connection: close\r\n"
		"Cache-Control: no-store\r\n"
		"%s\r\n",
		code, ctype, body_len, extra_hdr ? extra_hdr : "");
	c->resp_body = body;
	c->resp_body_len = body_len;
	c->resp_bkp_mtd = bkp_mtd;
	c->resp_total_len = c->resp_hdr_len + body_len;
	c->resp_active = 1;
	tcp_pump_tx(c);
}

static int ci_prefix(const char *s, const char *p)
{
	while (*p) {
		char a = *s++, b = *p++;
		if (a >= 'A' && a <= 'Z')
			a += 'a' - 'A';
		if (b >= 'A' && b <= 'Z')
			b += 'a' - 'A';
		if (a != b)
			return 0;
	}
	return 1;
}

static void dispatch_http_request(struct tcp_conn *c)
{
	const char *req = (const char *)c->rx_hdr;
	char method[8], path[512];
	uint32_t i = 0, j = 0;
	static char json_buf[512];
	struct web_resp r;
	const uint8_t *body = (const uint8_t *)UPLOAD_BUF_ADDR;
	uint32_t body_len = c->rx_content_len;

	/* If a chunk completes while the NAND job is pumping the network, the
	 * web API refuses non-GET requests (g_web_pumping => 404). Defer the
	 * dispatch to the normal main-loop path instead. */
	if (g_web_pumping) {
		c->dispatch_pending = 1;
		return;
	}

	/* [UPL] debug line disabled */
	(void)body_len;

	while (i < c->rx_hdr_len && req[i] != ' ' && j + 1 < sizeof(method))
		method[j++] = req[i++];
	method[j] = '\0';
	while (i < c->rx_hdr_len && req[i] == ' ')
		i++;
	j = 0;
	while (i < c->rx_hdr_len && req[i] != ' ' && req[i] != '\r' &&
	       j + 1 < sizeof(path))
		path[j++] = req[i++];
	path[j] = '\0';

	{
	int handled = webapi_handle(method, path, body, body_len, &r);

	/* This request is fully parsed and answered.  Reset the per-connection
	 * HTTP parse state so a kept-alive connection (browser reusing the
	 * same TCP slot for the next POST) starts a fresh request instead of
	 * appending the new header into the body path (which corrupted chunks
	 * at random and showed up as a slot-header CRC failure). */
	c->rx_hdr_len = 0;
	c->rx_hdr_done = 0;
	c->rx_is_upload = 0;
	c->rx_body_got = 0;
	c->rx_content_len = 0;
	c->rx_ooo = 0;
	c->rx_dup = 0;
	c->rx_fut = 0;
	c->rx_segs = 0;
	c->rx_bytes = 0;

	if (!handled) {
		bsnprintf(json_buf, sizeof(json_buf), "{\"error\":\"not found\"}");
		start_http_resp(c, 404, "application/json", NULL,
				(const uint8_t *)json_buf, (uint32_t)bw_strlen(json_buf), -1);
		return;
	}
	c->resp_is_bkp = r.is_backup;
	start_http_resp(c, r.code, r.ctype ? r.ctype : "application/json",
			r.extra_hdr, r.body, r.len, r.stream_mtd);
	}
}

static void rx_body_crc_log(struct tcp_conn *c);

static void parse_http_headers(struct tcp_conn *c)
{
	uint32_t i;
	for (i = 0; i + 4 <= c->rx_hdr_len; i++) {
		if (c->rx_hdr[i] == '\r' && c->rx_hdr[i + 1] == '\n' &&
		    c->rx_hdr[i + 2] == '\r' && c->rx_hdr[i + 3] == '\n') {
			uint32_t hdr_end = i + 4U;
			uint32_t extra = c->rx_hdr_len - hdr_end;
			uint32_t line_start = 0;
			c->rx_hdr[i + 2] = '\0';
			c->rx_hdr_done = 1;
			c->rx_content_len = 0;

			while (line_start < i) {
				if (ci_prefix((const char *)&c->rx_hdr[line_start],
					      "content-length:")) {
					const char *p = (const char *)&c->rx_hdr[line_start + 15];
					uint32_t cl = 0;
					while (*p == ' ' || *p == '\t')
						p++;
					while (*p >= '0' && *p <= '9') {
						cl = cl * 10U + (uint32_t)(*p - '0');
						p++;
					}
					c->rx_content_len = cl;
				}
				while (line_start < i && c->rx_hdr[line_start] != '\n')
					line_start++;
				line_start++;
			}

			{
				uint32_t max_upload = 0;
				if (bw_strncmp((const char *)c->rx_hdr, "POST /api/write/", 16) == 0)
					max_upload = 4U * 1024U * 1024U;
				else if (bw_strncmp((const char *)c->rx_hdr, "POST /api/", 10) == 0)
					max_upload = 4096U;

				if (max_upload != 0 && c->rx_content_len > 0 &&
				    c->rx_content_len <= max_upload) {
					c->rx_is_upload = 1;
					c->rx_body_got = 0;
					if (extra) {
						uint32_t cp = (extra > c->rx_content_len) ? c->rx_content_len : extra;
						bw_memcpy((void *)UPLOAD_BUF_ADDR, c->rx_hdr + hdr_end, cp);
						c->rx_body_got = cp;
					}
					bprintf("[SKD848] Receiving upload: %u bytes...\n",
						c->rx_content_len);
					if (c->rx_body_got >= c->rx_content_len) {
						tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
						rx_body_crc_log(c);
						dispatch_http_request(c);
					}
				} else {
					dispatch_http_request(c);
				}
			}
			return;
		}
	}
}


static void conn_free(struct tcp_conn *c, int complete)
{
	if (c->resp_is_bkp) {
		c->resp_is_bkp = 0;
		webapi_backup_stream_end(complete);
	}
	c->state = TS_FREE;
}

static void rx_body_crc_log(struct tcp_conn *c)
{
	if (c->rx_content_len >= 65536U) {
		char rb[160];
		uint32_t off = 0, want = 0;
		int haveoff = 0, havewant = 0;
		const char *p = (const char *)c->rx_hdr;
		/* find "offset=" and "crc=" in the request line (rx_hdr has the full header) */
		{
			const char *q = p;
			while (*q && q - p < (int)c->rx_hdr_len) {
				if (q[0]=='o'&&q[1]=='f'&&q[2]=='f'&&q[3]=='s'&&q[4]=='e'&&q[5]=='t'&&q[6]=='=') {
					uint32_t v=0; const char *r=q+7;
					while (*r>='0'&&*r<='9') { v=v*10+(uint32_t)(*r-'0'); r++; }
					off=v; haveoff=1; break;
				}
				q++;
			}
		}
		{
			const char *q = p;
			while (*q && q - p < (int)c->rx_hdr_len) {
				if (q[0]=='c'&&q[1]=='r'&&q[2]=='c'&&q[3]=='=') {
					uint32_t v=0; const char *r=q+4; int any=0;
					while (1) {
						char ch=*r;
						if (ch>='0'&&ch<='9') v=(v<<4)|(uint32_t)(ch-'0');
						else if (ch>='a'&&ch<='f') v=(v<<4)|(uint32_t)(ch-'a'+10);
						else if (ch>='A'&&ch<='F') v=(v<<4)|(uint32_t)(ch-'A'+10);
						else break;
						r++; any=1;
					}
					if (any) { want=v; havewant=1; }
					break;
				}
				q++;
			}
		}
		bsnprintf(rb, sizeof(rb), "[RX] bodycrc=%08x len=%u off=%u want=%08x segs=%u sum=%u s1=%u sl=%u fpool=%u\n",
		          (unsigned)crc32_ieee((const void *)UPLOAD_BUF_ADDR,
		                               c->rx_content_len),
		          (unsigned)c->rx_content_len,
		          (unsigned)(haveoff ? off : 0xffffffffU),
		          (unsigned)(havewant ? want : 0),
		          (unsigned)c->rx_segs, (unsigned)c->rx_sum,
		          (unsigned)c->rx_first_seq, (unsigned)c->rx_last_seq,
		          (unsigned)(pp_r(PP_BMU_FREE_CNT0) & 0x3fffU));
		web_log_add(rb);
	}
}

/* Feed one in-order TCP data segment (after the IP/TCP headers already parsed)
 * into the HTTP parser/upload buffer. */
static void tcp_accept_data(struct tcp_conn *c, const uint8_t *payload, uint32_t dlen)
{
	c->rcv_nxt += dlen;
	if (!c->rx_hdr_done) {
		uint32_t cp = dlen;
		if (c->rx_hdr_len + cp > sizeof(c->rx_hdr) - 1U)
			cp = sizeof(c->rx_hdr) - 1U - c->rx_hdr_len;
		if (cp) {
			bw_memcpy(c->rx_hdr + c->rx_hdr_len, payload, cp);
			c->rx_hdr_len += cp;
		}
		parse_http_headers(c);
		if (c->rx_hdr_done && c->rx_is_upload && cp < dlen &&
		    c->rx_body_got < c->rx_content_len) {
			uint32_t rem_seg = dlen - cp;
			uint32_t rem_body = c->rx_content_len - c->rx_body_got;
			uint32_t bcp = (rem_seg > rem_body) ? rem_body : rem_seg;
			if (!c->rx_first_seq) c->rx_first_seq = c->rcv_nxt - dlen;
			c->rx_last_seq = c->rcv_nxt - dlen;
			c->rx_sum += bcp;
			if (!c->rx_first_seq) c->rx_first_seq = c->rcv_nxt - dlen;
			c->rx_last_seq = c->rcv_nxt - dlen;
			c->rx_sum += bcp;
			bw_memcpy((void *)(UPLOAD_BUF_ADDR + c->rx_body_got),
				  payload + cp, bcp);
			c->rx_body_got += bcp;
			c->rx_segs++;
			c->rx_bytes += bcp;
			if (c->rx_body_got >= c->rx_content_len) {
				tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
				rx_body_crc_log(c);
				dispatch_http_request(c);
			}
		}
		if (c->rx_hdr_done && !c->resp_active)
			tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
	} else if (c->rx_is_upload && c->rx_body_got < c->rx_content_len) {
		uint32_t rem = c->rx_content_len - c->rx_body_got;
		uint32_t cp = (dlen > rem) ? rem : dlen;
		if (!c->rx_first_seq) c->rx_first_seq = c->rcv_nxt - dlen;
		c->rx_last_seq = c->rcv_nxt - dlen;
		c->rx_sum += cp;
		bw_memcpy((void *)(UPLOAD_BUF_ADDR + c->rx_body_got), payload, cp);
		c->rx_body_got += cp;
		c->rx_segs++;
		c->rx_bytes += cp;
		tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
		if (c->rx_body_got >= c->rx_content_len) {
			rx_body_crc_log(c);
			dispatch_http_request(c);
		}
	} else {
		tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
	}
}

static void handle_tcp(int port, const uint8_t *eth_src, uint32_t src_ip,
		       uint32_t dst_ip, const uint8_t *tcp, uint32_t tcp_len)
{
	uint16_t src_port, dst_port, hlen, dlen;
	uint32_t seq, ack, wnd;
	uint8_t flags;
	struct tcp_conn *c = NULL;
	int i;
	uint64_t now = get_time_ms();

	if (tcp_len < 20U)
		return;
	src_port = be16_r(tcp + 0);
	dst_port = be16_r(tcp + 2);
	seq = be32_r(tcp + 4);
	ack = be32_r(tcp + 8);
	hlen = (uint16_t)((tcp[12] >> 4) * 4U);
	flags = tcp[13];
	wnd = be16_r(tcp + 14);
	if (hlen < 20U || hlen > tcp_len)
		return;
	dlen = (uint16_t)(tcp_len - hlen);

	if (dst_port != 80U) {
		if (!(flags & TCP_RST_F))
			tcp_send_rst(port, eth_src, dst_ip, src_ip, dst_port, src_port,
				     seq, ack, flags);
		return;
	}

	for (i = 0; i < TCP_SLOTS; i++) {
		if (g_conns[i].state != TS_FREE &&
		    g_conns[i].remote_ip == src_ip &&
		    g_conns[i].remote_port == src_port &&
		    g_conns[i].local_ip == dst_ip) {
			c = &g_conns[i];
			break;
		}
	}

	if (flags & TCP_RST_F) {
		if (c)
			conn_free(c, 0);
		return;
	}

	if (flags & TCP_SYN_F) {
		/* Retransmitted SYN for a connection we already created: resend the
		 * same SYN-ACK. Resetting the connection here wiped rx_hdr/rcv_nxt
		 * mid-upload and made the remaining body bytes get parsed as an
		 * HTTP request (stray 491-byte response, chunk never completes). */
		if (c && c->state == TS_SYN_RCVD) {
			tcp_send_seg(c, TCP_SYN_F | TCP_ACK_F, c->iss, NULL, 0);
			return;
		}
		if (c && c->state != TS_FREE) {
			/* established conn + stray SYN: ignore, keep state */
			return;
		}
		if (!c) {
			int oldest = 0;
			for (i = 0; i < TCP_SLOTS; i++) {
				if (g_conns[i].state == TS_FREE) {
					c = &g_conns[i];
					break;
				}
				if (g_conns[i].last_act_ms < g_conns[oldest].last_act_ms)
					oldest = i;
			}
			if (!c)
				c = &g_conns[oldest];
		}
		bw_memset(c, 0, sizeof(*c));
		c->state = TS_SYN_RCVD;
		c->local_ip = dst_ip;
		c->remote_ip = src_ip;
		c->local_port = 80U;
		c->remote_port = src_port;
		c->out_port = port;
		bw_memcpy(c->remote_mac, eth_src, 6);
		g_iss_seed += 0x01010101U;
		c->iss = g_iss_seed;
		c->snd_una = c->iss;
		c->snd_nxt = c->iss + 1U;
		c->rcv_nxt = seq + 1U;
		c->peer_wnd = wnd ? wnd : TCP_MSS;
		c->last_act_ms = now;
		c->last_tx_ms = now;
		tcp_send_seg(c, TCP_SYN_F | TCP_ACK_F, c->iss, NULL, 0);
		return;
	}

	if (!c) {
		tcp_send_rst(port, eth_src, dst_ip, src_ip, dst_port, src_port,
			     seq, ack, flags);
		return;
	}

	c->out_port = port;
	c->last_act_ms = now;
	c->peer_wnd = wnd ? wnd : c->peer_wnd;

	if (flags & TCP_ACK_F) {
		if (c->state == TS_SYN_RCVD && ack == c->iss + 1U) {
			c->state = TS_ESTAB;
			c->snd_una = ack;
		} else if ((int32_t)(ack - c->snd_una) > 0 &&
			   (int32_t)(ack - c->snd_nxt) <= 0) {
			c->snd_una = ack;
			if (c->state == TS_FIN_WAIT &&
			    c->snd_una == c->iss + 1U + c->resp_total_len + 1U) {
				if (c->pending_reboot && !g_reboot_requested) {
					g_reboot_requested = 1;
					g_reboot_at_ms = now + 150ULL;
				}
				conn_free(c, 1);
				return;
			}
		}
	}

	if (dlen > 0) {
		const uint8_t *payload = tcp + hlen;
		if (seq == c->rcv_nxt) {
			tcp_accept_data(c, payload, dlen);
		} else {
			c->rx_ooo++;
			if ((int32_t)(seq - c->rcv_nxt) < 0)
				c->rx_dup++;
			else
				c->rx_fut++;
			/* Out-of-order or duplicate: ACK current rcv_nxt (same as
			 * sg350h/g7615). The peer retransmits the missing bytes. */
			tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
		}
	}

	if (flags & TCP_FIN_F) {
		if (seq == c->rcv_nxt)
			c->rcv_nxt += 1U;
		if (c->pending_reboot && !g_reboot_requested) {
			g_reboot_requested = 1;
			g_reboot_at_ms = now + 150ULL;
		}
		tcp_send_seg(c, TCP_ACK_F, c->snd_nxt, NULL, 0);
		if (c->state == TS_FIN_WAIT) {
			/* Only free once the peer ACKed our FIN too.  Freeing as soon
			 * as our response data was ACKed left the peer's ACK-FIN
			 * unanswered -> we replied RST -> the browser aborted the
			 * whole chunked upload ("分段 x MiB 传输中断"). */
			int done = (c->snd_una >= c->iss + 1U + c->resp_total_len + 1U);
			if (done) {
				conn_free(c, 1);
				return;
			}
		}
	}

	if (c->resp_active)
		tcp_pump_tx(c);
}

__attribute__((noinline))
static void process_eth_frame(int port, const uint8_t *pkt, uint32_t len)
{
	uint16_t ethertype;
	const uint8_t *ip;
	uint32_t ihl, tot_len, src_ip, dst_ip;
	uint8_t proto;

	if (len < 14U)
		return;
	ethertype = be16_r(pkt + 12);
	if (ethertype == 0x0806U) {
		handle_arp(port, pkt, len);
		return;
	}
	if (ethertype != 0x0800U || len < 34U)
		return;

	ip = pkt + 14;
	if ((ip[0] >> 4) != 4U)
		return;
	ihl = (uint32_t)(ip[0] & 0x0fU) * 4U;
	tot_len = be16_r(ip + 2);
	if (ihl < 20U || tot_len < ihl || 14U + tot_len > len)
		return;

	proto = ip[9];
	src_ip = be32_r(ip + 12);
	dst_ip = be32_r(ip + 16);

	if (proto == 17U && tot_len >= ihl + 8U) {
		const uint8_t *udp = ip + ihl;
		if (be16_r(udp + 2) == 67U)
			handle_dhcp(port, udp, tot_len - ihl);
		return;
	}

	if (!is_our_ip(dst_ip))
		return;

	if (proto == 1U)
		handle_icmp(port, pkt + 6, src_ip, dst_ip, ip + ihl, tot_len - ihl);
	else if (proto == 6U)
		handle_tcp(port, pkt + 6, src_ip, dst_ip, ip + ihl, tot_len - ihl);
}

#if defined(SKD848)
static void eth_poll_rx(void)
{
	int q;
	for (q = 7; q >= 0; q--) {
		uint32_t reg = pp_r(PP_DMA_RX_CNT((uint32_t)q));
		uint32_t pon_cnt = (reg >> 16) & 0xffffU;
		uint32_t sw_cnt = reg & 0xffffU;
		/* PP_DMA_RX_CNT can briefly wrap to 0xffff/0xfffc (-1/-4) when
		 * a 310ms NAND write pauses RX servicing. Treating those as
		 * 65535 packets used to advance g_rx_idx by 65535 and corrupt
		 * the RX ring permanently. Skip negative counts. */
		if ((int16_t)sw_cnt < 0 || (int16_t)pon_cnt < 0) {
			static uint32_t negcnt;
			if (++negcnt <= 8) {
				char nb[96];
				bsnprintf(nb, sizeof(nb),
				          "[RX] NEGCNT q=%d reg=%08x sw=%u pon=%u\n",
				          q, (unsigned)reg,
				          (unsigned)sw_cnt, (unsigned)pon_cnt);
				web_log_add(nb);
			}
			continue;
		}
		g_dbg_rxq += sw_cnt;
		if (q < 8) g_dbg_qcnt[q] += sw_cnt;

		if (pon_cnt) {
			struct pp_rx_desc *ring = (struct pp_rx_desc *)
				(RX_RINGS_PA + (uintptr_t)(8 + q) * BW_RX_RING_DEPTH * sizeof(*ring));
			uint32_t n = 0;
			while (n < pon_cnt) {
				uint32_t take = pon_cnt - n;
				uint32_t k;
				if (take > 64U)
					take = 64U;
				for (k = 0; k < take; k++) {
					struct pp_rx_desc *d = &ring[g_rx_idx[8 + q]];
					dcache_inval_range(d, sizeof(*d));
					{
						uint16_t bp = (uint16_t)((d->w2 >> 2) & 0xffffU);
						int jumbo = (int)((d->w3 >> 30) & 1U);
						if (bp < BW_BP_NORMAL_NUM) {
							g_bp_ctx_q = 8 + q; g_bp_ctx_idx = (int)g_rx_idx[8 + q];
							bmu_free_bp(bp, jumbo);
						}
					}
					g_rx_idx[8 + q] = (g_rx_idx[8 + q] + 1U) &
							  (BW_RX_RING_DEPTH - 1U);
				}
				n += take;
				pp_release_rx_desc(8 + q, take, n == pon_cnt ? 1 : 0);
			}
		}

		if (sw_cnt) {
			struct pp_rx_desc *ring = (struct pp_rx_desc *)
				(RX_RINGS_PA + (uintptr_t)q * BW_RX_RING_DEPTH * sizeof(*ring));
			uint32_t n = 0;
			while (n < sw_cnt) {
				uint32_t take = sw_cnt - n;
				uint32_t k;
				if (take > 32U)
					take = 32U;
				for (k = 0; k < take; k++) {
					struct pp_rx_desc *d = &ring[g_rx_idx[q]];
					dcache_inval_range(d, sizeof(*d));
					{
						uint32_t w1 = d->w1;
						uint32_t w2 = d->w2;
						uint32_t w3 = d->w3;
						uint16_t bp = (uint16_t)((w2 >> 2) & 0xffffU);
						uint16_t len = (uint16_t)((w2 >> 18) & 0x3fffU);
						int jumbo = (int)((w3 >> 30) & 1U);
						int src_port = (int)((w1 >> 3) & 0x1fU) - 1;
						if (bp < BW_BP_NORMAL_NUM && len > 0U && len <= 2016U) {
							uint8_t *buf = (uint8_t *)(POOL0_PA +
								(uintptr_t)bp * BW_BP_STRIDE);
							dcache_inval_range(buf,
								(BW_PKT_HEADROOM + len + 63U) & ~63U);
							if (src_port >= 0 && src_port < BW_NR_PORTS) {
								g_eth_rx_cnt++;
								process_eth_frame(src_port,
									buf + BW_PKT_HEADROOM, len);
							}
							g_bp_ctx_q = q; g_bp_ctx_idx = (int)g_rx_idx[q];
							bmu_free_bp(bp, jumbo);
						} else if (bp < BW_BP_NORMAL_NUM) {
							g_dbg_rxdrop++;
							g_bp_ctx_q = q; g_bp_ctx_idx = (int)g_rx_idx[q];
							bmu_free_bp(bp, jumbo);
						}
					}
					g_rx_idx[q] = (g_rx_idx[q] + 1U) &
						      (BW_RX_RING_DEPTH - 1U);
				}
				n += take;
				pp_release_rx_desc(q, take, n == sw_cnt ? 1 : 0);
			}
		}
	}
}
#endif /* SKD848 */

/* G7615 (ZX279132) front-panel lamps, from the board DTS gpio-leds:
 * power, pon, los, net, lan1..4, usb, wlan, wps, phone (all active-low). */
#if defined(SOC_ZX279132)
static const uint32_t g_panel_leds[] = {
	GPIO_LED_POWER, GPIO_LED_PON, GPIO_LED_FAULT, GPIO_LED_WAN,
	37, 69, 70, 71, 65, GPIO_LED_WLAN, 38, 13,
};
#elif defined(SKD848)
/* SKD848 (ZX279131): measured 2026-12-24 - only these 3 front-panel lamps
 * are controllable GPIOs (active-low): phone 73, usb1 9, usb2 6. The other
 * lamps are driven by switch/PHY hardware and cannot be flashed via GPIO. */
static const uint32_t g_panel_leds[] = {
	/* SK-D847-probed lamps (sibling ZX279131 board) */
	GPIO_LED_POWER, GPIO_LED_PON, GPIO_LED_FAULT, GPIO_LED_WAN,
	GPIO_LED_WLAN, GPIO_LED_WPS, GPIO_LED_USB1_SIB, GPIO_LED_USB2_SIB,
	/* SKD848 measured 2026-12-24 */
	GPIO_LED_PHONE, GPIO_LED_USB1, GPIO_LED_USB2,
};
#else
static const uint32_t g_panel_leds[] = {
	GPIO_LED_POWER, GPIO_LED_PON, GPIO_LED_FAULT, GPIO_LED_WAN, GPIO_LED_WLAN,
};
#endif

/* Entering Web recovery: flash every panel lamp for 5 s (same indication
 * as the SG350H framework), then leave only the power lamp steady on. */
/* Panel lamp table for this board (SKD848: 11 controllable panel pads). */
#define PANEL_LED_COUNT (sizeof(g_panel_leds) / sizeof(g_panel_leds[0]))

/* Own the panel pads as early as the loader runs: vendor U-Boot does no LED
 * init, so every lamp is still on when we take over. All panel lamps off,
 * then the power lamp steady on. Pins 10/11 (keyboard pads) are parked too. */
void panel_leds_init(void)
{
	unsigned i;
	for (i = 0; i < PANEL_LED_COUNT; i++)
		led_set(g_panel_leds[i], 0);
	led_set(10U, 0);
	led_set(11U, 0);
	led_set(GPIO_LED_POWER, 1);
}

/* Entering Web recovery: flash every panel lamp for 5 s (same indication
 * as the SG350H framework), then leave only the power lamp steady on. */
static void web_leds_flash(void)
{
	uint64_t t0 = get_time_ms();
	int phase = -1;
	unsigned i;

	panel_leds_init();
	for (i = 0; i < PANEL_LED_COUNT; i++)
		led_dbg_dump(g_panel_leds[i]);

	for (;;) {
		uint64_t dt = get_time_ms() - t0;
		int p = (int)((dt / 200ULL) & 1ULL);
		if (dt >= 5000ULL)
			break;
		if (p != phase) {
			phase = p;
			for (i = 0; i < PANEL_LED_COUNT; i++)
				led_set(g_panel_leds[i], p);
		}
		mdelay(10);
	}
	panel_leds_init();
}

static int g_web_exit_requested = 0;
static uint64_t g_web_exit_at_ms = 0;

void web_request_exit(void)
{
	g_web_exit_requested = 1;
	g_web_exit_at_ms = get_time_ms() + 1500ULL; /* flush HTTP response first */
}

__attribute__((noinline))
static void skd848_dbg_line(void)
{
	/* [DBG] periodic debug line disabled for release */
}


/* Diagnostic: dump any connection that is mid-upload/response so a stalled
 * chunk is visible on the serial console (state, how much body arrived, snd/ack). */
static void skd848_conn_dump(void)
{
	int i;
	for (i = 0; i < TCP_SLOTS; i++) {
		struct tcp_conn *c = &g_conns[i];
		if (c->state == TS_FREE)
			continue;
		if (!c->rx_hdr_done && c->rx_hdr_len == 0 && !c->resp_active)
			continue;
		bprintf("[CONN%u] st=%d got=%u/%u hdr=%d up=%d rs=%d rn=%08x sn=%08x su=%08x ooo=%u/%u dp=%d\n",
		        (unsigned)i, (int)c->state, c->rx_body_got, c->rx_content_len,
		        c->rx_hdr_done, c->rx_is_upload, c->resp_active,
		        c->rcv_nxt, c->snd_nxt, c->snd_una,
		        (unsigned)c->rx_ooo, (unsigned)c->rx_fut, c->dispatch_pending);
	}
}

int g_web_pumping;

/* Called from the NAND layer while a long flash job / chunk write is running:
 * service incoming packets (status/log GETs, ICMP) without re-entering the
 * job scheduler. */
static void web_pump_net(void)
{
	int i;

	if (g_web_pumping)
		return;
	g_web_pumping = 1;
	eth_poll_rx();
	for (i = 0; i < TCP_SLOTS; i++) {
		if (g_conns[i].state != TS_FREE && g_conns[i].resp_active)
			tcp_pump_tx(&g_conns[i]);
	}
	g_web_pumping = 0;
}

void bootweb_server_run(const uint8_t mac[6], const char *sn)
{
	uint64_t last_phy_ms = 0, last_tcp_ms = 0;

	(void)sn;
	bw_memcpy(g_mac, mac, 6);
	bw_memset(g_conns, 0, sizeof(g_conns));
	g_reboot_requested = 0;
	g_web_exit_requested = 0;
	g_bkp_cached_mtd = -1;
	g_bkp_cached_lidx = 0xffffffffU;
	bw_memset(g_bkp_map_ready, 0, sizeof(g_bkp_map_ready));

	bprintf("[SKD848] Starting HTTP Recovery Server (http://192.168.0.1/)...\n");

	web_leds_flash();

	/* Do NOT scan UBI (1669 blocks on the slow Denali PIO NAND driver)
	 * before bringing up the network: the Web API calls ubi_get_status()
	 * on demand (status / ubi-attach / backup / flash) once the link is
	 * already usable. */
	zx_eth_hw_init(g_mac);
	nand_set_pump(web_pump_net);

	{
	uint64_t last_dbg_ms = 0, last_wdt_ms = 0, last_conn_ms = 0;
	uint32_t last_dbg_rx = 0, last_dbg_tx = 0;
	/* [SKD848] MAC/WDT line disabled for release */
	for (;;) {
		uint64_t now = get_time_ms();
		uint64_t ta, tb, tc, td;
		int i;

		ta = now;
		/* A chunk that completed inside web_pump_net (during a NAND
		 * write) was deferred; its body is still sitting in UPLOAD_BUF.
		 * Dispatch it BEFORE eth_poll_rx() — otherwise the next chunk's
		 * segments are received first and overwrite UPLOAD_BUF, so the
		 * deferred write sees the NEXT chunk's bytes (random chunk CRC
		 * mismatch that retries seemingly at random). */
		{
			int ci;
			for (ci = 0; ci < TCP_SLOTS; ci++) {
				if (g_conns[ci].state != TS_FREE &&
				    g_conns[ci].dispatch_pending) {
					g_conns[ci].dispatch_pending = 0;
					dispatch_http_request(&g_conns[ci]);
				}
			}
		}
		eth_poll_rx();
		tx_reclaim();
		tb = get_time_ms();
		now = tb;

		/* Pump TCP responses every loop so ACKs drain immediately;
		 * only the 30s idle timeout check is throttled to 50ms. */
		for (i = 0; i < TCP_SLOTS; i++) {
			if (g_conns[i].state != TS_FREE) {
				if (g_conns[i].resp_active)
					tcp_pump_tx(&g_conns[i]);
				if (now - last_tcp_ms >= 50ULL &&
				    now > g_conns[i].last_act_ms &&
				    (now - g_conns[i].last_act_ms) > 30000ULL)
					conn_free(&g_conns[i], 0);
			}
		}
		if (now - last_tcp_ms >= 50ULL)
			last_tcp_ms = now;
		tc = get_time_ms();

		/* Poll PHY every 100ms instead of 500ms: avoids DHCP Discover
		 * arriving before the SMAC port is enabled (1-2s retry delay). */
		if (tc - last_phy_ms >= 100ULL) {
			last_phy_ms = tc;
			phy_poll_once();
		}
		td = get_time_ms();

		webapi_poll();

		/* long-loop detector: a single iteration >150ms means some handler
		 * (NAND/UBI scan, commit) is blocking the RX loop. */
		{
			uint64_t te = get_time_ms();
			(void)te; (void)td;
		}

		/* harness: watchdog feed + 3s liveness line (rx/tx + BMU credit) */
		if (tc - last_wdt_ms >= 1000ULL) {
			last_wdt_ms = tc;
			wdt_feed();
		}
		if (tc - last_dbg_ms >= 3000ULL) {
			last_dbg_ms = tc;
			last_dbg_rx = g_eth_rx_cnt;
			last_dbg_tx = g_eth_tx_cnt;
			skd848_dbg_line();
		}

		if (g_reboot_requested && now >= g_reboot_at_ms)
			soc_reset();
		if (g_web_exit_requested && now >= g_web_exit_at_ms) {
			bprintf("[SKD848] Exiting HTTP Recovery Server, back to serial\n");
			return;
		}
	}
	}
}
