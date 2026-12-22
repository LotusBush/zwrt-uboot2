/* SPDX-License-Identifier: GPL-2.0 */
/* SG350H (ZX279133) direct-GE ethernet using the old U-Boot SG350H driver
 * hardware core (zx279133_*.c) ported into the standalone loader. */
#include <asm/io.h>
#include <asm/unaligned.h>
#include <linux/string.h>
#include "zx279133.h"

#define BW_NR_PORTS		3
static const uint8_t g_phy_addr[BW_NR_PORTS] = { 11, 12, 13 };
static const uint8_t g_phy_hwport[BW_NR_PORTS] = { 2, 3, 4 };
static const uint8_t g_phy_smac[BW_NR_PORTS] = { 1, 2, 3 };
static int g_phy_state[BW_NR_PORTS];
static uint64_t g_phy_restart_ms;
uint32_t g_eth_rx_cnt, g_eth_tx_cnt;
static uint8_t g_mac[6];

extern const uint8_t sg350h_ppu_start[], sg350h_ppu_end[];

/* ---------- MDIO (ZX279133 controller, MDIO0 at 0x14f01000) ---------- */
#define ZX_MDIO_WDATA	0x04
#define ZX_MDIO_RDATA	0x08
#define ZX_MDIO_C45REG	0x0c
#define ZX_MDIO_STAT	0x10
#define ZX_MDIO_CMD	0x14
static int mdio_xfer(uint32_t ctl)
{
	uint64_t t0 = get_time_ms();
	mmio_w32(MDIO_BASE + ZX_MDIO_STAT, 0);
	mmio_w32(MDIO_BASE + ZX_MDIO_CMD, ctl | (1U << 14));
	while (!(mmio_r32(MDIO_BASE + ZX_MDIO_STAT) & 1U)) {
		if (get_time_ms() - t0 > 20ULL) {
			mmio_w32(MDIO_BASE + ZX_MDIO_STAT, 0);
			mmio_w32(MDIO_BASE + ZX_MDIO_CMD, ctl);
			return -1;
		}
		udelay(50);
	}
	mmio_w32(MDIO_BASE + ZX_MDIO_STAT, 0);
	mmio_w32(MDIO_BASE + ZX_MDIO_CMD, ctl);
	return 0;
}
static int mdio_read_reg(int addr, int reg)
{
	uint32_t ctl = (1U << 12) | (2U << 10) |
	               (((uint32_t)addr & 0x1f) << 5) | ((uint32_t)reg & 0x1f);
	if (mdio_xfer(ctl) != 0)
		return -1;
	return (int)(mmio_r32(MDIO_BASE + ZX_MDIO_RDATA) & 0xffffU);
}
static int mdio_write_reg(int addr, int reg, uint16_t val)
{
	uint32_t ctl = (1U << 12) | (1U << 10) |
	               (((uint32_t)addr & 0x1f) << 5) | ((uint32_t)reg & 0x1f);
	mmio_w32(MDIO_BASE + ZX_MDIO_WDATA, val);
	return mdio_xfer(ctl);
}
static void mdio_init_hw(void)
{
	uint32_t v = mmio_r32(LSP1CRPM_BASE + 0x04U);
	mmio_w32(LSP1CRPM_BASE + 0x04U, v | 0x3U);
	udelay(10);
	v = mmio_r32(LSP1CRPM_BASE + 0x04U);
	mmio_w32(LSP1CRPM_BASE + 0x04U, v & ~(1U << 4));
	udelay(350);
	v = mmio_r32(LSP1CRPM_BASE + 0x04U);
	mmio_w32(LSP1CRPM_BASE + 0x04U, v | (1U << 4));
	udelay(350);
}

/* ---------- IDM ring / NPPT state ---------- */
static struct zx279133_nppt_config g_cfg;
static struct zx279133_nppt_state g_state;
static struct zx279133_idm_ring g_ring;
static int g_eth_started;

static void eth_tx_send(int port, const uint8_t *frame, uint32_t len);

static void send_gratuitous_arp(int port)
{
	static const uint8_t bcast[6] = { 0xff,0xff,0xff,0xff,0xff,0xff };
	uint8_t frame[42];
	bw_memcpy(frame, bcast, 6);
	bw_memcpy(frame + 6, g_mac, 6);
	frame[12] = 0x08; frame[13] = 0x06;
	frame[14] = 0; frame[15] = 1;
	frame[16] = 0x08; frame[17] = 0x00;
	frame[18] = 6; frame[19] = 4;
	frame[20] = 0; frame[21] = 1;
	bw_memcpy(frame + 22, g_mac, 6);
	be32_w(frame + 28, 0xc0a80001U);
	bw_memcpy(frame + 32, bcast, 6);
	be32_w(frame + 36, 0xc0a80001U);
	eth_tx_send(port, frame, sizeof(frame));
	bprintf("[ARP] gratuitous announce on LAN%d\n", port + 2);
}

/* genphy_parse_link equivalent (old U-Boot drivers/net/phy/phy.c):
 * gigabit = MII_STAT1000 & (MII_CTRL1000 << 2); bit 0x0800 = 1000FD,
 * bit 0x0400 = 1000HD.  100M/10M come from ANAR & LPA, else BMCR. */
static int phy_speed_duplex(int phy, int *speed, int *duplex)
{
	int bmcr = mdio_read_reg(phy, 0);
	int ctrl1000 = mdio_read_reg(phy, 0x09);
	int stat1000 = mdio_read_reg(phy, 0x0a);
	int adv = mdio_read_reg(phy, 0x04);
	int lpa = mdio_read_reg(phy, 0x05);
	uint32_t gblpa;

	if (bmcr < 0)
		return -1;
	if (bmcr & 0x1000) { /* autoneg enabled */
		gblpa = (uint32_t)stat1000 &
			((uint32_t)(ctrl1000 < 0 ? 0 : ctrl1000) << 2);
		if (gblpa & 0x0c00) {
			*speed = 1000;
			*duplex = (gblpa & 0x0800) ? 1 : 0;
			return 0;
		}
		if (adv >= 0 && lpa >= 0) {
			int common = adv & lpa;
			if (common & 0x0180) {
				*speed = 100;
				*duplex = (common & 0x0100) ? 1 : 0;
				return 0;
			}
			if (common & 0x0040) {
				*speed = 10;
				*duplex = 1;
				return 0;
			}
		}
	}
	*speed = (bmcr & 0x2000) ? 100 : 10;
	*duplex = (bmcr & 0x0100) ? 1 : 0;
	return 0;
}

static void phy_poll_once(void)
{
	int i;
	for (i = 0; i < BW_NR_PORTS; i++) {
		int bmsr, link, spd = 1000, dpx = 1;
		mdio_read_reg(g_phy_addr[i], 0x01);
		bmsr = mdio_read_reg(g_phy_addr[i], 0x01);
		link = (bmsr >= 0) && (bmsr & 0x0004) && (bmsr & 0x0020) &&
		       (get_time_ms() - g_phy_restart_ms >= 300ULL);
		if (!link) {
			if (g_phy_state[i] != -1) {
				g_phy_state[i] = -1;
				zx279133_smac_link_down((void *)NPPT_BASE, g_phy_smac[i]);
			}
			continue;
		}
		if (g_phy_state[i] != 1) {
			phy_speed_duplex(g_phy_addr[i], &spd, &dpx);
			if (zx279133_smac_link_up((void *)NPPT_BASE, g_phy_smac[i], spd, dpx) == 0) {
				g_phy_state[i] = 1;
				bprintf("[SG350H] LAN%d link up (%dM %s)\n",
				        i + 2, spd, dpx ? "full" : "half");
				send_gratuitous_arp(i);
			}
		}
	}
}

static void sg350h_dma_publish(void *cpu, size_t size)
{
	dcache_clean_range(cpu, size);
	__asm__ volatile("dsb sy" ::: "memory");
}

static void zx_eth_hw_init(const uint8_t mac[6])
{
	const char *stage = NULL;
	int ret, i;
	static const uint8_t zero[6] = {0};

	bw_memcpy(g_mac, mac, 6);
	if (g_eth_started)
		return;

	mdio_init_hw();
	for (i = 0; i < BW_NR_PORTS; i++) {
		int bmcr;
		g_phy_state[i] = -1;
		mdio_write_reg(g_phy_addr[i], 0x17, 0x2448);
		mdio_write_reg(g_phy_addr[i], 0x15, 0x0000);
		bmcr = mdio_read_reg(g_phy_addr[i], 0x00);
		if (bmcr >= 0)
			mdio_write_reg(g_phy_addr[i], 0x00,
			               (uint16_t)(((uint32_t)bmcr & ~0x0800U) | 0x1200U));
	}
	/* Restarting ANEG leaves BMSR link/ANEGCOMPLETE latched for a short
	 * window; polling at once reports a false "link up" with stale
	 * speed/duplex and the ARP announce is lost before the link is really
	 * trained (random slow/never ping until ANEG finishes).  Wait for the
	 * PHY to drop the old link state first, like the old driver's
	 * zx_ge_phy_wait_link() then poll. */
	mdelay(300);
	g_phy_restart_ms = get_time_ms();
	bprintf("[ETH] t=%llu ms: phy restart done\n", (unsigned long long)get_time_ms());

	g_cfg.base = (void *)NPPT_BASE;
	g_cfg.pps = (void *)PPS_BASE;
	g_cfg.topcrm = (void *)TOPCRM_BASE;
	g_cfg.cci = (void *)0x10e00078UL;
	g_cfg.bmu.cpu = (void *)0x94000000UL; g_cfg.bmu.phys = 0x94000000UL;
	g_cfg.bmu.size = 0x01400000UL; g_cfg.bmu.publish = sg350h_dma_publish;
	g_cfg.hash.cpu = (void *)0x95400000UL; g_cfg.hash.phys = 0x95400000UL;
	g_cfg.hash.size = 0x01000000UL; g_cfg.hash.publish = sg350h_dma_publish;
	g_cfg.seddr.cpu = (void *)0x91000000UL; g_cfg.seddr.phys = 0x91000000UL;
	g_cfg.seddr.size = 0x02000000UL; g_cfg.seddr.publish = sg350h_dma_publish;
	g_cfg.mcode = sg350h_ppu_start;
	g_cfg.mcode_size = (size_t)(sg350h_ppu_end - sg350h_ppu_start);

	bw_memset(&g_ring, 0, sizeof(g_ring));
	g_ring.cpu = (void *)0x96400000UL;
	g_ring.dma = 0x96400000U;
	g_ring.size = 0x00c00000UL;
	g_ring.regs = NULL;

	bprintf("[ETH] t=%llu ms: pp init done\n", (unsigned long long)get_time_ms());
	ret = zx279133_nppt_prepare(&g_cfg, &g_state, mac, &stage);
	bprintf("[ETH] t=%llu ms: nppt prepare ret=%d\n", (unsigned long long)get_time_ms(), ret);
	if (ret) {
		bprintf("[SG350H] NPPT %s failed (%d)\n", stage ? stage : "?", ret);
		return;
	}
	ret = zx279133_idm_ring_prepare((void *)NPPT_BASE, &g_ring);
	if (ret) {
		bprintf("[SG350H] IDM ring prepare failed (%d)\n", ret);
		return;
	}
	ret = zx279133_idm_resume(&g_ring);
	bprintf("[ETH] t=%llu ms: idm resume ret=%d\n", (unsigned long long)get_time_ms(), ret);
	if (ret) {
		bprintf("[SG350H] IDM resume failed (%d)\n", ret);
		return;
	}
	ret = zx279133_lan_set_cpu_mac((void *)NPPT_BASE, (void *)PPS_BASE, mac);
	if (ret) {
		bprintf("[SG350H] CPU MAC set failed (%d)\n", ret);
		return;
	}
	g_eth_started = 1;
	(void)zero;
	bprintf("[ETH] t=%llu ms: link poll\n", (unsigned long long)get_time_ms());
	phy_poll_once();
	bprintf("[ETH] t=%llu ms: eth init end\n", (unsigned long long)get_time_ms());
}

static void tx_reclaim(void) { }

static void eth_tx_send(int port, const uint8_t *frame, uint32_t len)
{
	if (!g_eth_started)
		return;
	g_eth_tx_cnt++;
	if (port >= 0 && port < BW_NR_PORTS) {
		zx279133_idm_send(&g_ring, frame, len, g_phy_hwport[port]);
		return;
	}
	{
		int p, any = 0;
		for (p = 0; p < BW_NR_PORTS; p++) {
			if (g_phy_state[p] == 1) {
				zx279133_idm_send(&g_ring, frame, len, g_phy_hwport[p]);
				any = 1;
			}
		}
		if (!any) {
			for (p = 0; p < BW_NR_PORTS; p++)
				zx279133_idm_send(&g_ring, frame, len, g_phy_hwport[p]);
		}
	}
}

static void eth_poll_rx(void)
{
	uint8_t *pkt = NULL;
	int len, src, port;

	if (!g_eth_started)
		return;
	len = zx279133_idm_recv(&g_ring, 0, &pkt);
	if (len <= 0)
		return;
	g_eth_rx_cnt++;
	if (g_eth_rx_cnt == 1U)
		bprintf("[NET] first RX at t=%llu ms (len=%d)\n",
		        (unsigned long long)get_time_ms(), len);
	src = (int)((le32_r(&g_ring.held->length_flags) >> 16) & 0x3f);
	port = 0;
	if (src == 3) port = 1;
	else if (src == 4) port = 2;
	else if (src == 2) port = 0;
	process_eth_frame(port, pkt, (uint32_t)len);
	zx279133_idm_free_pkt(&g_ring, pkt, (unsigned int)len);
}
