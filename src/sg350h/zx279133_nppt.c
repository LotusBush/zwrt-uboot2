// SPDX-License-Identifier: GPL-2.0+
/* ZX279133 TOPCRM and IDM CCI setup from ZWRT patches 100 and 330. */

#include <asm/io.h>
#include <linux/bitfield.h>
#include <linux/errno.h>
#include "zx279133.h"

#define TOPCRM_NPPT_MUX		0x0c
#define TOPCRM_NPPT_PARENT	GENMASK(26, 24)
#define TOPCRM_NPPT_416MHZ	6
#define TOPCRM_PON_GATE		0x48
#define TOPCRM_NPPT_GATES	(BIT(0) | BIT(1) | BIT(2) | BIT(7) | \
				 BIT(10) | BIT(12))
#define IDM_CCI_CONFIG		0x00200020

extern int bprintf(const char *fmt, ...);
extern uint64_t get_time_ms(void);
#define NPPT_T() bprintf("[NPPT] t=%llu ms after %s\n", (unsigned long long)get_time_ms(), stage)

/* The caller serializes access to the shared engine. */
void zx279133_nppt_clocks_enable(void __iomem *topcrm, void __iomem *cci,
				struct zx279133_nppt_clocks *saved)
{
	saved->mux = readl(topcrm + TOPCRM_NPPT_MUX) & TOPCRM_NPPT_PARENT;
	saved->gates = readl(topcrm + TOPCRM_PON_GATE) & TOPCRM_NPPT_GATES;
	saved->cci[0] = readl(cci);
	saved->cci[1] = readl(cci + 4);

	clrsetbits_le32(topcrm + TOPCRM_NPPT_MUX, TOPCRM_NPPT_PARENT,
			FIELD_PREP(TOPCRM_NPPT_PARENT, TOPCRM_NPPT_416MHZ));
	writel(IDM_CCI_CONFIG, cci);
	writel(IDM_CCI_CONFIG, cci + 4);
	setbits_le32(topcrm + TOPCRM_PON_GATE, TOPCRM_NPPT_GATES);
	readl(topcrm + TOPCRM_PON_GATE);
}

/* Restore only after the caller has quiesced packet admission and DMA. */
void zx279133_nppt_clocks_restore(void __iomem *topcrm, void __iomem *cci,
				 const struct zx279133_nppt_clocks *saved)
{
	clrsetbits_le32(topcrm + TOPCRM_PON_GATE, TOPCRM_NPPT_GATES,
			saved->gates);
	writel(saved->cci[0], cci);
	writel(saved->cci[1], cci + 4);
	clrsetbits_le32(topcrm + TOPCRM_NPPT_MUX, TOPCRM_NPPT_PARENT,
			saved->mux);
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
		zx279133_smac_link_down(base, index);
	clrbits_le32(xmac0 + NPPT_XMAC_TX_CTRL, NPPT_XMAC_ENABLE);
	clrbits_le32(xmac1 + NPPT_XMAC_TX_CTRL, NPPT_XMAC_ENABLE);
	readl(xmac1 + NPPT_XMAC_TX_CTRL);
}

/* Caller owns the engine and must keep PHY/MAC and IDM admission stopped. */
int zx279133_nppt_prepare(const struct zx279133_nppt_config *cfg,
			 struct zx279133_nppt_state *state, const u8 *mac,
			 const char **failed_stage)
{
	static const u32 vid0[] = { 0xffc00000, 0x0000ffff, 0xffffffff, 0x00003fff };
	const char *stage;
	unsigned int port;
	int ret;

	*failed_stage = NULL;
	if (state->clocked)
		return -EBUSY;

	zx279133_nppt_clocks_enable(cfg->topcrm, cfg->cci, &state->clocks);
	state->clocked = true;
	nppt_close_macs(cfg->base);

	stage = "TM core";
	ret = zx279133_tm_core_prepare(cfg->base, &state->tm, &cfg->bmu);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "USCH/UOPC";
	ret = zx279133_lan_tm_prepare(cfg->base, &state->lan_tm);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "SE frontend/hash";
	ret = zx279133_se_frontend_prepare(cfg->pps, &state->frontend, &cfg->hash);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "SE PLCR";
	ret = zx279133_se_plcr_prepare(cfg->pps);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "SE descriptors";
	ret = zx279133_se_tables_prepare(cfg->pps);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "SE-DDR";
	ret = zx279133_seddr_prepare(cfg->pps, &state->seddr, &cfg->seddr);
	if (ret)
		goto fail;
	NPPT_T();
	zx279133_se_stat_runtime_prepare(cfg->pps);

	stage = "PPU native microcode";
	ret = zx279133_ppu_load_native(cfg->base, cfg->pps, cfg->mcode, cfg->mcode_size);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "PPU base tables";
	ret = zx279133_ppu_tables_prepare(cfg->pps, mac, &state->tables);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "SPA";
	ret = zx279133_spa_prepare(cfg->base, mac, &state->spa);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "NP runtime";
	ret = zx279133_np_runtime_prepare(cfg->base, &state->runtime,
					 NPPT_BMU_NORMAL_COUNT);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "MF CPU route";
	ret = zx279133_mf_prepare(cfg->base, cfg->pps);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "internal LAN route";
	for (port = 2; port <= 4; port++) {
		ret = zx279133_direct_lan_route(cfg->base, cfg->pps, port);
		if (ret)
			goto fail;
	}
	stage = "global LAN route";
	ret = zx279133_lan_global_route(cfg->base, cfg->pps, &state->lan_tm);
	if (ret)
		goto fail;
	NPPT_T();
	stage = "SDT0 VID 0";
	ret = zx279133_smmu0_write(cfg->pps, 12288U << 7, vid0,
				   ARRAY_SIZE(vid0), 0x8c000000);
	if (ret)
		goto fail;
	NPPT_T();

	state->route_clock = readl(cfg->base + NPPT_ROUTE_CLK);
	state->phy_refclk = readl(cfg->base + NPPT_GEPHY_REFCLK);
	clrbits_le32(cfg->base + NPPT_ROUTE_CLK, NPPT_ROUTE_CLK_EN);
	setbits_le32(cfg->base + NPPT_GEPHY_REFCLK, NPPT_GEPHY_REFCLK_25M);
	state->port_clocks_set = true;
	return 0;

fail:
	*failed_stage = stage;
	zx279133_nppt_restore(cfg, state);
	return ret;
}

/* Stop and drain IDM and the MACs before restoring shared resources. */
void zx279133_nppt_restore(const struct zx279133_nppt_config *cfg,
			   struct zx279133_nppt_state *state)
{
	if (!state->clocked)
		return;
	if (state->port_clocks_set) {
		writel(state->phy_refclk, cfg->base + NPPT_GEPHY_REFCLK);
		writel(state->route_clock, cfg->base + NPPT_ROUTE_CLK);
		state->port_clocks_set = false;
	}
	zx279133_np_runtime_restore(cfg->base, &state->runtime);
	zx279133_spa_restore(cfg->base, &state->spa);
	zx279133_ppu_tables_restore(cfg->pps, &state->tables);
	zx279133_seddr_restore(cfg->pps, &state->seddr);
	zx279133_se_frontend_restore(cfg->pps, &state->frontend);
	zx279133_lan_tm_restore(cfg->base, &state->lan_tm);
	zx279133_tm_core_restore(cfg->base, &state->tm);
	zx279133_nppt_clocks_restore(cfg->topcrm, cfg->cci, &state->clocks);
	state->clocked = false;
}
