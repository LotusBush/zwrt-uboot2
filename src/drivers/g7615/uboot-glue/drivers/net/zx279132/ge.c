#include <asm/io.h>
// SPDX-License-Identifier: GPL-2.0-only
/* ZTE G7615 (ZX279132) internal GMII ports on the shared packet engine. */

#include <asm/byteorder.h>
#include <command.h>
#include <env.h>
#include <console.h>
#include <dm.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/string.h>
#include <asm/unaligned.h>
#include <miiphy.h>
#include <net.h>
#include <phy.h>
#include <time.h>
#include "zx279132.h"

struct zx_ge_parent {
	struct zx279132_nppt_config cfg;
	struct zx279132_nppt_state state;
	struct zx279132_idm_ring ring;
	struct udevice *owner;
	u8 mac[ETH_ALEN];
	u8 primary_hw_port;	/* ZWRT: multi_port TX outport (G7615 = 6) */
	bool multi_port_mode;
	bool mac_valid;
};

struct zx_ge_port {
	const struct zx279132_port_profile *profile;
	struct phy_device *phy;
	bool phy_configured;
};

static struct zx_ge_parent *zx_ge_dbg_parent;
static unsigned long dbg_tx_try, dbg_tx_ok, dbg_rx_try, dbg_rx_ok;
static u8 dbg_smac_idx;
static bool dbg_frame_dumped;

static int zx_ge_parent_probe(struct udevice *dev)
{
	struct zx_ge_parent *shared = dev_get_priv(dev);
	struct zx279132_nppt_config *cfg = &shared->cfg;
	u32 v;

	cfg->base = dev_remap_addr_index(dev, 0);
	cfg->pps = dev_remap_addr_index(dev, 1);
	cfg->topcrm = dev_remap_addr_index(dev, 2);
	cfg->cci = dev_remap_addr_index(dev, 3);
	if (!cfg->base || !cfg->pps || !cfg->topcrm || !cfg->cci)
		return -EINVAL;
	/* G7615 DTS maps PON WAN to hw_port 0 and the separate primary XMAC1
	 * GE netdev to hw_port 6. U-Boot exposes lan2/lan3/lan4 independently,
	 * so each send uses its own physical GE port while global PPU WAN stays 0.
	 */
	shared->multi_port_mode = true;
	shared->primary_hw_port = 6;
	printf("G7615 GE: per-interface TX outport; XMAC1=port %u PON=port 0\n",
	       shared->primary_hw_port);
	return 0;
}

static int zx_ge_port_bind(struct udevice *dev)
{
	const char *label = dev_read_string(dev, "label");

	if (!label || !*label)
		return -EINVAL;
	return device_set_name(dev, label);
}

static int zx_ge_port_probe(struct udevice *dev)
{
	static const struct zx279132_port_profile ports[] = {
		{ .port_idx = 2, .smac_idx = 1, .hw_port = 2, .phy_addr = 11 },
		{ .port_idx = 1, .smac_idx = 2, .hw_port = 3, .phy_addr = 12 },
		{ .port_idx = 0, .smac_idx = 3, .hw_port = 4, .phy_addr = 13 },
	};
	struct zx_ge_port *port = dev_get_priv(dev);
	ofnode phy, bus;
	u32 reg, phy_addr;
	int ret;

	ret = dev_read_u32(dev, "reg", &reg);
	if (ret || reg < 1 || reg > ARRAY_SIZE(ports) ||
	    dev_read_phy_mode(dev) != PHY_INTERFACE_MODE_GMII)
		return -EINVAL;
	port->profile = &ports[reg - 1];
	phy = dev_get_phy_node(dev);
	if (!ofnode_valid(phy) || ofnode_read_u32(phy, "reg", &phy_addr) ||
	    phy_addr != port->profile->phy_addr)
		return -EINVAL;
	bus = ofnode_get_parent(phy);
	if (!ofnode_valid(bus) || ofnode_get_addr(bus) != 0x14f01000)
		return -EINVAL;
	return 0;
}

/* ZWRT sg351_ge_phy_hw_init(): internal C22 PHY enable and AN restart. */
static int zx_ge_phy_hw_init(struct phy_device *phy)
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

/*
 * Optional recovery-mode LED tick. The failsafe code overrides this weak
 * symbol so the front-panel lamps keep blinking while the (slow) PHY link
 * wait below runs during web-recovery startup. No-op everywhere else.
 */
void __attribute__((weak)) zx_recovery_led_tick(void) { }

/* BMSR link status is latched low. Use its second read for this open. */
static int zx_ge_phy_wait_link(struct phy_device *phy)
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
		zx_recovery_led_tick();	/* keep recovery lamps blinking */
	} while (get_timer(start) < CONFIG_PHY_ANEG_TIMEOUT);

	return -ETIMEDOUT;
}

static int zx_ge_start(struct udevice *dev)
{
	struct zx_ge_parent *shared = dev_get_priv(dev_get_parent(dev));
	struct zx_ge_port *port = dev_get_priv(dev);
	struct eth_pdata *pdata = dev_get_plat(dev);
	const char *stage = NULL;
	int ret;

	if (shared->owner)
		return shared->owner == dev ? 0 : -EBUSY;
	zx_ge_dbg_parent = shared;
	dbg_smac_idx = port->profile->smac_idx;
	{
		const char *gmac = env_get("gmac");
		if (gmac) {
			string_to_enetaddr(gmac, pdata->enetaddr);
			printf("%s: gmac override %pM\n", dev->name, pdata->enetaddr);
		}
	}
	if (!is_valid_ethaddr(pdata->enetaddr))
		return -EINVAL;

	if (!shared->ring.active) {
		ret = zx279132_ge_board_resources(&shared->cfg, &shared->ring);
		if (ret) {
			printf("%s: G7615 DMA/PPU resources unavailable (%d)\n",
			       dev->name, ret);
			return ret;
		}
		ret = zx279132_nppt_prepare(&shared->cfg, &shared->state,
					    pdata->enetaddr, &stage);
		if (ret) {
			printf("%s: NPPT %s failed (%d)\n", dev->name,
			       stage ? stage : "state", ret);
			return ret;
		}
		ret = zx279132_idm_ring_prepare(shared->cfg.base, &shared->ring);
		if (ret) {
			printf("%s: IDM setup failed (%d)\n", dev->name, ret);
			zx279132_nppt_restore(&shared->cfg, &shared->state);
			return ret;
		}
		memcpy(shared->mac, pdata->enetaddr, ETH_ALEN);
		shared->mac_valid = true;
	}

	stage = "IDM resume";
	ret = zx279132_idm_resume(&shared->ring);
	if (ret)
		goto pause;
	if (!shared->mac_valid || memcmp(shared->mac, pdata->enetaddr, ETH_ALEN)) {
		stage = "CPU MAC table";
		/* A failed update can leave only some WANID slots changed. */
		shared->mac_valid = false;
		ret = zx279132_lan_set_cpu_mac(shared->cfg.base, shared->cfg.pps,
					      pdata->enetaddr);
		if (ret)
			goto pause;
		memcpy(shared->mac, pdata->enetaddr, ETH_ALEN);
		shared->mac_valid = true;
	}
	stage = "PHY connect";
	if (!port->phy)
		port->phy = dm_eth_phy_connect(dev);
	if (!port->phy) {
		ret = -ENODEV;
		goto pause;
	}
	if (!port->phy_configured) {
		stage = "PHY config";
		ret = phy_config(port->phy);
		if (ret)
			goto pause;
		port->phy_configured = true;
	}
	stage = "internal PHY init";
	ret = zx_ge_phy_hw_init(port->phy);
	if (ret)
		goto shutdown;
	stage = "PHY link";
	ret = zx_ge_phy_wait_link(port->phy);
	if (ret)
		goto shutdown;
	stage = "SMAC link";
	ret = zx279132_smac_link_up(shared->cfg.base, port->profile->smac_idx,
				    port->phy->speed, port->phy->duplex);
	if (ret)
		goto shutdown;
	/* SG350H (verified working) configures down_port/global route once in
	 * lan_global_route() at init; no per-eth_start set_active_port step. */
	shared->owner = dev;
	printf("%s: PHY%u SMAC%u port %u, %d Mb/s %s duplex\n",
	       dev->name, port->profile->phy_addr, port->profile->smac_idx,
	       port->profile->hw_port, port->phy->speed,
	       port->phy->duplex == DUPLEX_FULL ? "full" : "half");
	return 0;

shutdown:
	phy_shutdown(port->phy);
pause:
	zx279132_idm_pause(&shared->ring);
	printf("%s: %s failed (%d)\n", dev->name, stage, ret);
	return ret;
}

#define ZX_GE_PPU_ME_COUNT 16

static void zx_ge_ppu_me_snapshot(void __iomem *pps, u64 in[ZX_GE_PPU_ME_COUNT],
				  u64 out[ZX_GE_PPU_ME_COUNT])
{
	unsigned int me;

	for (me = 0; me < ZX_GE_PPU_ME_COUNT; me++) {
		u32 base = 0x922e0 + me * 8;
		in[me] = (u64)readl(pps + base + 4) << 32 | readl(pps + base);
		base += 0xc0;
		out[me] = (u64)readl(pps + base + 4) << 32 | readl(pps + base);
	}
}

static int zx_ge_send(struct udevice *dev, void *packet, int length)
{
	struct zx_ge_parent *shared = dev_get_priv(dev_get_parent(dev));
	struct zx_ge_port *port = dev_get_priv(dev);
	u64 ppu_in_before[ZX_GE_PPU_ME_COUNT], ppu_out_before[ZX_GE_PPU_ME_COUNT];
	u64 ppu_in_after[ZX_GE_PPU_ME_COUNT], ppu_out_after[ZX_GE_PPU_ME_COUNT];
	u32 boundary_before[6], boundary_after[6], boundary_late[6];
	u32 smac_ready_before, smac_ready_after, smac_ready_late;
	u32 smac_en_before, smac_en_after, smac_en_late;
	u32 smac_frames_before, smac_frames_after, smac_frames_late;
	u32 all_frames_before[4], all_frames_after[4], all_frames_late[4];
	unsigned int mac_i;
	void __iomem *smac = shared->cfg.base +
		ZX279132_SMAC_BASE(port->profile->smac_idx);
	static const u32 boundary_regs[6] = {
		0x2c054, 0x340bc, 0x34108, 0x34134, 0xc0f0, 0x00fc,
	};
	int ret;

	if (shared->owner != dev)
		return -ENETDOWN;
	dbg_tx_try++;
	if (!dbg_frame_dumped && length >= ETH_HLEN) {
		dbg_frame_dumped = true;
		printf("[GE] first TX len=%d dst=%pM src=%pM type=%04x\n",
		       length, (u8 *)packet, (u8 *)packet + 6,
		       get_unaligned_be16((u8 *)packet + 12));
	}
	smac_ready_before = readl(shared->cfg.base +
		ZX279132_SMAC_SOPC_READY(port->profile->smac_idx));
	smac_en_before = readl(shared->cfg.base +
		ZX279132_SMAC_SOPC_SEND_ENABLE(port->profile->smac_idx));
	smac_frames_before = readl(smac + 0x0718);
	for (mac_i = 0; mac_i < 4; mac_i++)
		all_frames_before[mac_i] = readl(shared->cfg.base +
			ZX279132_SMAC_BASE(mac_i) + 0x0718);
	zx_ge_ppu_me_snapshot(shared->cfg.pps, ppu_in_before, ppu_out_before);
	{
		unsigned int i;

		for (i = 0; i < ARRAY_SIZE(boundary_regs); i++)
			boundary_before[i] = readl(shared->cfg.base + boundary_regs[i]);
	}
	ret = zx279132_idm_send(&shared->ring, packet, length,
				port->profile->hw_port);
	zx_ge_ppu_me_snapshot(shared->cfg.pps, ppu_in_after, ppu_out_after);
	smac_ready_after = readl(shared->cfg.base +
		ZX279132_SMAC_SOPC_READY(port->profile->smac_idx));
	smac_en_after = readl(shared->cfg.base +
		ZX279132_SMAC_SOPC_SEND_ENABLE(port->profile->smac_idx));
	smac_frames_after = readl(smac + 0x0718);
	for (mac_i = 0; mac_i < 4; mac_i++)
		all_frames_after[mac_i] = readl(shared->cfg.base +
			ZX279132_SMAC_BASE(mac_i) + 0x0718);
	{
		unsigned int i;

		for (i = 0; i < ARRAY_SIZE(boundary_regs); i++)
			boundary_after[i] = readl(shared->cfg.base + boundary_regs[i]);
	}
	/* IDM done is not a downstream completion. Give NP/TM/SOPC a short
	 * settling interval, then take a second post-send snapshot so delayed
	 * scheduler handoff is not mistaken for a stuck counter.
	 */
	udelay(100);
	{
		unsigned int i;

		for (i = 0; i < ARRAY_SIZE(boundary_regs); i++)
			boundary_late[i] = readl(shared->cfg.base + boundary_regs[i]);
	}
	smac_ready_late = readl(shared->cfg.base +
		ZX279132_SMAC_SOPC_READY(port->profile->smac_idx));
	smac_en_late = readl(shared->cfg.base +
		ZX279132_SMAC_SOPC_SEND_ENABLE(port->profile->smac_idx));
	smac_frames_late = readl(smac + 0x0718);
	for (mac_i = 0; mac_i < 4; mac_i++)
		all_frames_late[mac_i] = readl(shared->cfg.base +
			ZX279132_SMAC_BASE(mac_i) + 0x0718);
	if (dbg_tx_try <= 12) {
		unsigned int me;
		bool changed = false;

		printf("[PPU-TX] iface=%s ret=%d done=%u",
		       dev->name, ret, shared->ring.tx_done);
		for (me = 0; me < ZX_GE_PPU_ME_COUNT; me++) {
			u64 din = ppu_in_after[me] - ppu_in_before[me];
			u64 dout = ppu_out_after[me] - ppu_out_before[me];

			if (din || dout) {
				printf(" me%u=%llu/%llu", me,
				       (unsigned long long)din,
				       (unsigned long long)dout);
				changed = true;
			}
		}
		if (!changed)
			printf(" no-me-delta");
		printf(" | gate=%08x/%08x/%08x/%08x/%08x/%08x",
		       boundary_before[0], boundary_before[1], boundary_before[2],
		       boundary_before[3], boundary_before[4], boundary_before[5]);
		printf("->%08x/%08x/%08x/%08x/%08x/%08x late=%08x/%08x/%08x/%08x/%08x/%08x\n",
		       boundary_after[0], boundary_after[1], boundary_after[2],
		       boundary_after[3], boundary_after[4], boundary_after[5],
		       boundary_late[0], boundary_late[1], boundary_late[2],
		       boundary_late[3], boundary_late[4], boundary_late[5]);
		printf("[SMAC-GATE] smac=%u ready=%08x/%08x/%08x send_en=%08x/%08x/%08x tx_frames=%u/%u/%u\n",
		       port->profile->smac_idx, smac_ready_before, smac_ready_after,
		       smac_ready_late, smac_en_before, smac_en_after, smac_en_late,
		       smac_frames_before, smac_frames_after, smac_frames_late);
		printf("[SMAC-ALL] f0=%u/%u/%u f1=%u/%u/%u f2=%u/%u/%u f3=%u/%u/%u\n",
		       all_frames_before[0], all_frames_after[0], all_frames_late[0],
		       all_frames_before[1], all_frames_after[1], all_frames_late[1],
		       all_frames_before[2], all_frames_after[2], all_frames_late[2],
		       all_frames_before[3], all_frames_after[3], all_frames_late[3]);
	}
	if (!ret) {
		void __iomem *smac = shared->cfg.base + ZX279132_SMAC_BASE(port->profile->smac_idx);
		u32 tx_frames = readl(smac + 0x0718);
		u32 tx_octets = readl(smac + 0x0714);
		u32 sopc_en = readl(shared->cfg.base +
				    ZX279132_SMAC_SOPC_SEND_ENABLE(port->profile->smac_idx));
		u32 sopc_ready = readl(shared->cfg.base +
				       ZX279132_SMAC_SOPC_READY(port->profile->smac_idx));

		dbg_tx_ok++;
		if (dbg_tx_ok <= 8 || !(dbg_tx_ok & 0x3f))
			printf("[SMAC-TX] iface=%s smac=%u hwport=%u done=%u "
			       "frames=%u octets=%u send_en=%08x ready=%08x\n",
			       dev->name, port->profile->smac_idx,
			       port->profile->hw_port, shared->ring.tx_done,
			       tx_frames, tx_octets, sopc_en, sopc_ready);
	}
	if (ret == -ETIMEDOUT)
		printf("%s: IDM TX timeout on queue %u (last done %u)\n",
		       dev->name, ZX279132_CPU_TX_QUEUE, shared->ring.tx_done);
	return ret;
}

static int zx_ge_recv(struct udevice *dev, int flags, uchar **packet)
{
	struct zx_ge_parent *shared = dev_get_priv(dev_get_parent(dev));
	struct zx_ge_port *port = dev_get_priv(dev);
	int ret;

	if (shared->owner != dev)
		return -EAGAIN;
	dbg_rx_try++;
	ret = zx279132_idm_recv(&shared->ring, port->profile->hw_port, packet);
	if (!ret)
		dbg_rx_ok++;
	if (ret == -EIO)
		printf("%s: IDM RX descriptor outside the buffer pool\n", dev->name);
	return ret;
}

static int zx_ge_free_pkt(struct udevice *dev, uchar *packet, int length)
{
	struct zx_ge_parent *shared = dev_get_priv(dev_get_parent(dev));

	return zx279132_idm_free_pkt(&shared->ring, packet, length);
}

static void zx_ge_stop(struct udevice *dev)
{
	struct zx_ge_parent *shared = dev_get_priv(dev_get_parent(dev));
	struct zx_ge_port *port = dev_get_priv(dev);

	if (shared->owner != dev)
		return;
	zx279132_smac_link_down(shared->cfg.base, port->profile->smac_idx);
	zx279132_idm_pause(&shared->ring);
	phy_shutdown(port->phy);
	shared->owner = NULL;
}

/* G7615 failsafe debug: one-line IDM ring snapshot. */
void zx279132_ge_debug(void)
{
	struct zx_ge_parent *s = zx_ge_dbg_parent;
	struct zx279132_idm_rx_desc *rx;
	unsigned int q, pend = 0;
	char line[240];
	int n = 0;

	if (!s || !s->ring.regs)
		return;
	rx = (void *)((u8 *)s->ring.cpu + 0x020000U);
	line[0] = '\0';
	for (q = 0; q < ZX279132_IDM_CPU_RX_QUEUES; q++) {
		struct zx279132_idm_rx_desc *d;
		u16 c = zx279132_idm_rx_count(s->ring.regs, q);
		u32 addr;

		if (!c)
			continue;
		pend += c;
		d = rx + q * ZX279132_IDM_RX_RING_SIZE + s->ring.rx_cons[q];
		addr = le32_to_cpu(READ_ONCE(d->buf_pa));
		if (n < 8)
			n += snprintf(line + n, sizeof(line) - n,
				      " q%u=%u/cons%u/addr%08x", q, c,
				      s->ring.rx_cons[q], addr);
	}
	printf("[GE] tx_try=%lu tx_ok=%lu rx_try=%lu rx_ok=%lu\n",
	       dbg_tx_try, dbg_tx_ok, dbg_rx_try, dbg_rx_ok);
	{
		void __iomem *smac = s->cfg.base + ZX279132_SMAC_BASE(dbg_smac_idx);

		printf("[GE] NPPT_GLB=0x%08x\n", readl(s->cfg.base + 0x10));
	printf("[GE] TOPCRM mux=0x%08x gate44=0x%08x gate48=0x%08x\n",
	       readl(s->cfg.topcrm + 0x0c), readl(s->cfg.topcrm + 0x44),
	       readl(s->cfg.topcrm + 0x48));
	printf("[GE] SMAC%u stat tx_oct=%u tx_fr=%u rx_fr=%u rx_oct=%u\n",
		       dbg_smac_idx, readl(smac + 0x0714), readl(smac + 0x0718),
		       readl(smac + 0x0780), readl(smac + 0x0784));
	}
	printf("[GE] tx_done=%u tx_pend=%d paused=%d faulted=%d held=%d pollq=%u rx_pend=%u bp=%u |%s\n",
	       s->ring.tx_done, s->ring.tx_pending, s->ring.paused,
	       s->ring.faulted, s->ring.held != NULL, s->ring.poll_queue,
	       pend, s->ring.bp_prod, line);
}

static const struct eth_ops zx_ge_ops = {
	.start = zx_ge_start,
	.send = zx_ge_send,
	.recv = zx_ge_recv,
	.free_pkt = zx_ge_free_pkt,
	.stop = zx_ge_stop,
};

static const struct udevice_id zx_ge_parent_ids[] = {
	{ .compatible = "zte,zx279132-nppt" },
	{ }
};

U_BOOT_DRIVER(zx279132_nppt) = {
	.name = "zx279132_nppt",
	.id = UCLASS_NOP,
	.of_match = zx_ge_parent_ids,
	.bind = dm_scan_fdt_dev,
	.probe = zx_ge_parent_probe,
	.priv_auto = sizeof(struct zx_ge_parent),
};

static const struct udevice_id zx_ge_port_ids[] = {
	{ .compatible = "zte,zx279132-internal-ge" },
	{ }
};

U_BOOT_DRIVER(zx279132_ge) = {
	.name = "zx279132_ge",
	.id = UCLASS_ETH,
	.of_match = zx_ge_port_ids,
	.bind = zx_ge_port_bind,
	.probe = zx_ge_port_probe,
	.priv_auto = sizeof(struct zx_ge_port),
	.plat_auto = sizeof(struct eth_pdata),
	.ops = &zx_ge_ops,
};

static int do_zxgedbg(struct cmd_tbl *cmdtp, int flag, int argc,
		      char *const argv[])
{
	printf("[TXOUT] current tx outport=%d\n", zx279132_idm_get_tx_outport());
	struct zx_ge_parent *s = zx_ge_dbg_parent;

	zx279132_ge_debug();
	if (s && s->cfg.pps) {
		static const u32 pcs[] = { 0, 561, 668, 807, 6864, 16304 };
		unsigned int i;

		/* Read-only liveness: PC must advance if the PPU is executing. */
		printf("[PPU] clk=0x%08x run_pc0=0x%08x ",
		       readl(s->cfg.pps + 0x1c), readl(s->cfg.pps + 0x90d00));
		udelay(100);
		printf("pc1=0x%08x ", readl(s->cfg.pps + 0x90d00));
		udelay(100);
		printf("pc2=0x%08x\n", readl(s->cfg.pps + 0x90d00));
		{
			static const u16 pt_idx[] = { 0, 1, 128, 129, 256, 384 };
			unsigned int k;

			printf("[GLB8000] 0x%08x (down_port bits11:6=%u)\n",
		       readl(s->cfg.base + 0x8000),
		       (readl(s->cfg.base + 0x8000) >> 6) & 0x3f);
		printf("[PKT] ", s);
			for (k = 0; k < ARRAY_SIZE(pt_idx); k++) {
				u32 v = 0;
				if (!zx279132_spa_access(s->cfg.base, 0x40, pt_idx[k], &v, true))
					printf("%u=%08x ", pt_idx[k], v);
				else
					printf("%u=ERR ", pt_idx[k]);
			}
			printf("\n");
		}
		printf("[PPU] agclk=0x%08x pc=0x%08x rdy=0x%08x ikey=0x%08x smmu=0x%08x\n",
		       readl(s->cfg.pps + 0x1c), readl(s->cfg.pps + 0x90d00),
		       readl(s->cfg.pps + 0x90d04), readl(s->cfg.pps + 0x9043c),
		       readl(s->cfg.pps + 0x4801c));
		for (i = 0; i < ARRAY_SIZE(pcs); i++) {
			u64 inst[4];

			if (!zx279132_ppu_read_block(s->cfg.pps, pcs[i], inst))
				printf("[PPU] PC%u: %016llx %016llx %016llx %016llx\n",
				       pcs[i], (unsigned long long)inst[0],
				       (unsigned long long)inst[1],
				       (unsigned long long)inst[2],
				       (unsigned long long)inst[3]);
		}
	}
	return 0;
}

U_BOOT_CMD(
	zxgedbg, 1, 1, do_zxgedbg,
	"Dump ZX279132 GE/IDM ring state",
	""
);

static int do_txout(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	int v;

	if (argc < 2) {
		printf("[TXOUT] current=%d (usage: txout <3|4|5|6|0>)\n",
		       zx279132_idm_get_tx_outport());
		return 0;
	}
	v = (int)simple_strtoul(argv[1], NULL, 0);
	if (v < 0 || v > 6) {
		printf("[TXOUT] invalid %d\n", v);
		return 1;
	}
	zx279132_idm_set_tx_outport(v);
	printf("[TXOUT] set to %d\n", zx279132_idm_get_tx_outport());
	return 0;
}

U_BOOT_CMD(
	txout, 2, 1, do_txout,
	"Set ZX279132 IDM TX output port encoding",
	"[3|4|5|6] - set TX output port (0 = use hw_port)"
);

static int do_txf23(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	int v;

	if (argc < 2) {
		printf("[TXF23] current=%d (usage: txf23 <0|1>)\n",
		       zx279132_idm_get_f23());
		return 0;
	}
	v = (int)simple_strtoul(argv[1], NULL, 0);
	zx279132_idm_set_f23(!!v);
	printf("[TXF23] set to %d\n", zx279132_idm_get_f23());
	return 0;
}

U_BOOT_CMD(
	txf23, 2, 1, do_txf23,
	"Set ZX279132 IDM TX length_flags bit23",
	"<0|1> - bit23 (vendor U-Boot uses 1, data offset 128)"
);

static int do_txm4(struct cmd_tbl *cmdtp, int flag, int argc, char *const argv[])
{
	int v;
	if (argc < 2) {
		printf("[TXM4] current=%d (0=vendor, default=-1)\n", zx279132_idm_get_m4());
		return 0;
	}
	v = (int)simple_strtoul(argv[1], NULL, 0);
	zx279132_idm_set_m4(v);
	printf("[TXM4] set to %d\n", zx279132_idm_get_m4());
	return 0;
}
U_BOOT_CMD(txm4, 2, 1, do_txm4, "Set ZX279132 TX metadata[4]", "<val> - 0=vendor");
