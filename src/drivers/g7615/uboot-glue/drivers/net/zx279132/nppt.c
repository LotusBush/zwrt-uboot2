// SPDX-License-Identifier: GPL-2.0+
/* ZX279132 TOPCRM and IDM CCI setup from ZWRT patches 100 and 330. */

#include <asm/io.h>
#include <linux/bitfield.h>
#include <linux/errno.h>
#include "zx279132.h"

#define TOPCRM_NPPT_MUX		0x0c
#define TOPCRM_NPPT_PARENT	GENMASK(26, 24)
#define TOPCRM_NPPT_416MHZ	6
#define TOPCRM_PON_GATE		0x48
#define TOPCRM_UNI_SERDES_GATE	0x44
#define TOPCRM_NPPT_GATES	(BIT(0) | BIT(1) | BIT(2) | BIT(7) | \
				 BIT(10) | BIT(12))
#define IDM_CCI_CONFIG		0x00200020

/*
 * ZWRT patch 100/723: on ZX279132 the pon_core_wclk (0x48 BIT(4)),
 * pon_woe0_wclk (0x48 BIT(9)) and gephy_pclk (0x44 BIT(4)) must stay
 * enabled, and the NPPT clock mux is read-only (firmware-selected).
 */
#define TOPCRM_132_EXTRA_GATES	(BIT(4) | BIT(9))
#define TOPCRM_GEPHY_PCLK	BIT(4)

/* The caller serializes access to the shared engine. */
void zx279132_nppt_clocks_enable(void __iomem *topcrm, void __iomem *cci,
				struct zx279132_nppt_clocks *saved)
{
	saved->mux = readl(topcrm + TOPCRM_NPPT_MUX) & TOPCRM_NPPT_PARENT;
	saved->gates = readl(topcrm + TOPCRM_PON_GATE) &
		(TOPCRM_NPPT_GATES | TOPCRM_132_EXTRA_GATES);
	saved->uni_serdes_gate = readl(topcrm + TOPCRM_UNI_SERDES_GATE);
	/*
	 * ZX279132 has no IDM CCI syscon (0x10e00078/0x10e0007c); the vendor
	 * plat_132.ko never touches it.
	 */
	saved->cci[0] = 0;
	saved->cci[1] = 0;

	/* ZX279132: NPPT mux is read-only -- leave the firmware value alone. */
	setbits_le32(topcrm + TOPCRM_UNI_SERDES_GATE, TOPCRM_GEPHY_PCLK);
	setbits_le32(topcrm + TOPCRM_PON_GATE,
		     TOPCRM_NPPT_GATES | TOPCRM_132_EXTRA_GATES);
	readl(topcrm + TOPCRM_PON_GATE);
}

/* Restore only after the caller has quiesced packet admission and DMA. */
void zx279132_nppt_clocks_restore(void __iomem *topcrm, void __iomem *cci,
				 const struct zx279132_nppt_clocks *saved)
{
	clrsetbits_le32(topcrm + TOPCRM_PON_GATE,
			TOPCRM_NPPT_GATES | TOPCRM_132_EXTRA_GATES,
			saved->gates);
	clrsetbits_le32(topcrm + TOPCRM_UNI_SERDES_GATE, TOPCRM_GEPHY_PCLK,
			saved->uni_serdes_gate & TOPCRM_GEPHY_PCLK);
}

#define NPPT_ROUTE_CLK		0x019c
#define NPPT_ROUTE_CLK_EN	BIT(0)
#define NPPT_GEPHY_REFCLK	0x200018
#define NPPT_GEPHY_REFCLK_25M	BIT(12)
#define NPPT_BMU_NORMAL_COUNT	8160
#define NPPT_XMAC0_BASE		0x140000
#define NPPT_XMAC1_BASE		0x180000
#define NPPT_XMAC_RX_CTRL	0x0010
#define NPPT_XMAC_TX_CTRL	0x0000
#define NPPT_XMAC_ENABLE	BIT(0)

/* A preceding TFTP boot can leave MACs outside the recovery profile open. */
static void nppt_close_macs(void __iomem *base)
{
	void __iomem *xmac0 = base + NPPT_XMAC0_BASE;
	void __iomem *xmac1 = base + NPPT_XMAC1_BASE;
	unsigned int index;

	/* Follow the reference shutdown's RX-before-TX order for XMACs. */
	clrbits_le32(xmac0 + NPPT_XMAC_RX_CTRL, NPPT_XMAC_ENABLE);
	clrbits_le32(xmac1 + NPPT_XMAC_RX_CTRL, NPPT_XMAC_ENABLE);
	for (index = 0; index <= 3; index++)
		zx279132_smac_link_down(base, index);
	clrbits_le32(xmac0 + NPPT_XMAC_TX_CTRL, NPPT_XMAC_ENABLE);
	clrbits_le32(xmac1 + NPPT_XMAC_TX_CTRL, NPPT_XMAC_ENABLE);
	readl(xmac1 + NPPT_XMAC_TX_CTRL);
}

/* Caller owns the engine and must keep PHY/MAC and IDM admission stopped. */
int zx279132_nppt_prepare(const struct zx279132_nppt_config *cfg,
			 struct zx279132_nppt_state *state, const u8 *mac,
			 const char **failed_stage)
{
	static const u32 vid0[] = { 0xffc00000, 0x0000ffff, 0xffffffff, 0x00003fff };
	const char *stage;
	unsigned int port;
	int ret;

	*failed_stage = NULL;
	if (state->clocked)
		return -EBUSY;

	zx279132_nppt_clocks_enable(cfg->topcrm, cfg->cci, &state->clocks);
	state->clocked = true;
	nppt_close_macs(cfg->base);

	/*
	 * Native ZX279132 path from immortalwrt-wen: 62-instruction direct-
	 * forward PPU program, no ZWRT-133 mcode/L2 lookup.  The native PPU
	 * does not consume the SE frontend/hash/SDT0/SPA/ZWRT route tables,
	 * so skip all of them.  Only the NP core reset + PPU/SPA config are
	 * required; IDM rings are set up separately by idm_ring_prepare().
	 */
	stage = "native NP core";
	ret = zx279132_native_np_init(cfg->base, cfg->pps);
	if (ret)
		goto fail;
	stage = "native PPU/SPA";
	ret = zx279132_native_ppu_init(cfg->base, cfg->pps);
	if (ret)
		goto fail;
	/* G7615 internal GE uses LAN ports 2/3/4; set the 25MHz GEPHY refclk. */
	state->route_clock = readl(cfg->base + NPPT_ROUTE_CLK);
	state->phy_refclk = readl(cfg->base + NPPT_GEPHY_REFCLK);
	setbits_le32(cfg->base + NPPT_GEPHY_REFCLK, NPPT_GEPHY_REFCLK_25M);
	state->port_clocks_set = true;
	/* immortalwrt-wen probe(): after all NP/PPU/SPA/IDM init completes,
	 * enable SIPC global TX+RX (0x3).  native_np_init() deliberately wrote
	 * 0x2 (RX only) during reset to avoid TX during BIST.  Without this the
	 * SIPC TX gate stays closed: frames reach IDM/SMAC counters but never
	 * leave the chip (txdone == SMAC tx_fr, PC sees nothing).
	 */
	writel(0x3U, cfg->base + 0x04000);
	return 0;

	stage = "TM core";
	ret = zx279132_tm_core_prepare(cfg->base, &state->tm, &cfg->bmu);
	if (ret)
		goto fail;
	stage = "USCH/UOPC";
	ret = zx279132_lan_tm_prepare(cfg->base, &state->lan_tm);
	if (ret)
		goto fail;
	stage = "SE frontend/hash";
	ret = zx279132_se_frontend_prepare(cfg->pps, &state->frontend, &cfg->hash);
	if (ret)
		goto fail;
	stage = "SE PLCR";
	ret = zx279132_se_plcr_prepare(cfg->pps);
	if (ret)
		goto fail;
	stage = "SE descriptors";
	ret = zx279132_se_tables_prepare(cfg->pps);
	if (ret)
		goto fail;
	stage = "SE-DDR";
	ret = zx279132_seddr_prepare(cfg->pps, &state->seddr, &cfg->seddr);
	if (ret)
		goto fail;
	zx279132_se_stat_runtime_prepare(cfg->pps);

	stage = "PPU native microcode";
	ret = zx279132_ppu_load_native(cfg->base, cfg->pps, cfg->mcode, cfg->mcode_size);
	if (ret)
		goto fail;
	stage = "PPU base tables";
	ret = zx279132_ppu_tables_prepare(cfg->pps, mac, &state->tables);
	if (ret)
		goto fail;
	stage = "SPA";
	ret = zx279132_spa_prepare(cfg->base, mac, &state->spa);
	if (ret)
		goto fail;
	stage = "NP runtime";
	ret = zx279132_np_runtime_prepare(cfg->base, &state->runtime,
					 NPPT_BMU_NORMAL_COUNT);
	if (ret)
		goto fail;
	stage = "MF CPU route";
	ret = zx279132_mf_prepare(cfg->base, cfg->pps);
	if (ret)
		goto fail;
	stage = "internal LAN route";
	for (port = 2; port <= 4; port++) {
		ret = zx279132_direct_lan_route(cfg->base, cfg->pps, port);
		if (ret)
			goto fail;
	}
	/* ZWRT sg351_ports_bringup(): PON ingress (0) + PON WAN (6) WAN mode. */
	stage = "PON WAN route";
	ret = zx279132_direct_wan_route(cfg->base, cfg->pps, 0);
	if (ret)
		goto fail;
	ret = zx279132_direct_wan_route(cfg->base, cfg->pps, 6);
	if (ret)
		goto fail;
	stage = "global LAN route";
	ret = zx279132_lan_global_route(cfg->base, cfg->pps, &state->lan_tm);
	if (ret)
		goto fail;
	/*
	 * ZWRT patch 723 (ZX279132 wired bring-up): ERAM SDT0 (blocks
	 * 4096..8191) is not zeroed by hardware or the vendor U-Boot. Stale
	 * VID 1..4095 rows make PVID admission fail on the internal LAN ports.
	 */
	stage = "SDT0 clear";
	{
		static const u32 zero_row[4] = { 0, 0, 0, 0 };
		unsigned int vid;

		for (vid = 1; vid < 4096; vid++) {
			ret = zx279132_smmu0_write(cfg->pps,
					(ZX279132_SMMU0_ERAM_START_BLOCK + vid) << 7,
					zero_row, ARRAY_SIZE(zero_row), 0x8c000000);
			if (ret)
				goto fail;
		}
	}
	stage = "SDT0 VID 0";
	ret = zx279132_smmu0_write(cfg->pps, ZX279132_SMMU0_ERAM_START_BLOCK << 7, vid0,
				   ARRAY_SIZE(vid0), 0x8c000000);
	if (ret)
		goto fail;

	/* ZX279132: 0x019c/0x02438 mux bits are ZX279133-only. */
	state->route_clock = readl(cfg->base + NPPT_ROUTE_CLK);
	state->phy_refclk = readl(cfg->base + NPPT_GEPHY_REFCLK);
	setbits_le32(cfg->base + NPPT_GEPHY_REFCLK, NPPT_GEPHY_REFCLK_25M);
	state->port_clocks_set = true;
	return 0;

fail:
	*failed_stage = stage;
	zx279132_nppt_restore(cfg, state);
	return ret;
}

/* Stop and drain IDM and the MACs before restoring shared resources. */
void zx279132_nppt_restore(const struct zx279132_nppt_config *cfg,
			   struct zx279132_nppt_state *state)
{
	if (!state->clocked)
		return;
	if (state->port_clocks_set) {
		writel(state->phy_refclk, cfg->base + NPPT_GEPHY_REFCLK);
		state->port_clocks_set = false;
	}
	zx279132_np_runtime_restore(cfg->base, &state->runtime);
	zx279132_spa_restore(cfg->base, &state->spa);
	zx279132_ppu_tables_restore(cfg->pps, &state->tables);
	zx279132_seddr_restore(cfg->pps, &state->seddr);
	zx279132_se_frontend_restore(cfg->pps, &state->frontend);
	zx279132_lan_tm_restore(cfg->base, &state->lan_tm);
	zx279132_tm_core_restore(cfg->base, &state->tm);
	zx279132_nppt_clocks_restore(cfg->topcrm, cfg->cci, &state->clocks);
	state->clocked = false;
}
