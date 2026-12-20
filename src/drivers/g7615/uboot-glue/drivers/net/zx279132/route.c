// SPDX-License-Identifier: GPL-2.0-only
/* Internal direct-GE routes from ZWRT zx279132-np.c. */

#include <asm/io.h>
#include <asm/unaligned.h>
#include <linux/errno.h>
#include <linux/iopoll.h>
#include <linux/if_ether.h>
#include <linux/string.h>
#include "zx279132.h"

#define SPA_AUTO_GATE		0x00b8
#define SPA_AUTO_GATE_EN	BIT(12)
#define SPA_CMD			0x8054
#define SPA_STATUS		0x8058
#define SPA_DATA		0x805c
#define SPA_CMD_MASK		GENMASK(27, 0)
#define SPA_READ		BIT(27)

#define PPU_AGCLK		0x001c
#define PPU_AGCLK_MASK		GENMASK(12, 0)
#define SMMU_CMD		0x48004
#define SMMU_ADDR		0x48008
#define SMMU_WDATA		0x4800c
#define SMMU_STATUS		0x4801c
#define SMMU_RDATA		0x48024
#define SMMU_ADDR_MASK		GENMASK(27, 0)
#define SMMU_CMD_MASK		GENMASK(31, 11)
#define SMMU_READ		0x0c000000
#define SMMU_WRITE		0x8c000000
#define IND_TIMEOUT_US		1000

/* ZX279132 QMG shifts: pre-QMG blocks -8192, post-QMG blocks +3310. */
#define GLOBAL_ERAM_BASE	zx279132_eram_pre_qmg_block(16384U)
#define WANID_ERAM_BASE		zx279132_eram_pre_qmg_block(16386U)
#define WANID_COUNT		32
#define WANID_L3_MTU		1996
#define PPU_IKEY_AFULL		0x9043c
#define PPU_CLUSTER_ME		0x90350
#define PPU_CLUSTER_ME_WORDS	16
#define PPU_PKT_TYPE_DETAIL	0x9045c
#define MF_ERAM_BASE		zx279132_eram_pre_qmg_block(17106U)
#define PROTOCOL_ERAM_BASE	zx279132_eram_post_qmg_block(21266U)
#define PORT_TYPE_ERAM_BASE	zx279132_eram_post_qmg_block(23026U)
#define ERAM_BLOCK_SHIFT	7
#define LAN_ATTR		0x148c0000
#define WAN_ATTR		0x148e0000

int zx279132_spa_access(void __iomem *nppt, u32 mem, u32 word, u32 *value,
                      bool read)
{
	u32 gate = readl(nppt + SPA_AUTO_GATE);
	u32 cmd, status;
	int ret;

	if (gate & SPA_AUTO_GATE_EN)
		writel(gate & ~SPA_AUTO_GATE_EN, nppt + SPA_AUTO_GATE);
	ret = readl_poll_sleep_timeout(nppt + SPA_STATUS, status, status & BIT(0),
				 1, IND_TIMEOUT_US);
	if (ret)
		goto restore;
	cmd = (mem << 20) | word | (read ? SPA_READ : 0);
	clrsetbits_le32(nppt + SPA_CMD, SPA_CMD_MASK, cmd);
	if (read) {
		ret = readl_poll_sleep_timeout(nppt + SPA_STATUS, status,
					 status & BIT(0), 1, IND_TIMEOUT_US);
		if (!ret)
			*value = readl(nppt + SPA_DATA);
	} else {
		writel(*value, nppt + SPA_DATA);
	}
restore:
	if (gate & SPA_AUTO_GATE_EN)
		writel(gate, nppt + SPA_AUTO_GATE);
	return ret;
}

static int spa_write(void __iomem *nppt, u32 mem, u32 word, u32 value)
{
	return zx279132_spa_access(nppt, mem, word, &value, false);
}

static int smmu_wait(void __iomem *pps)
{
	u32 status;

	return readl_poll_sleep_timeout(pps + SMMU_STATUS, status,
				  status & GENMASK(1, 0), 1, IND_TIMEOUT_US);
}

/* The caller serializes the shared indirect engines during NPPT setup. */
static int smmu_access(void __iomem *pps, u32 addr, const u32 *write_data,
		       unsigned int words, u32 cmd, u32 *read_data)
{
	bool paused = (readl(pps + PPU_AGCLK) & PPU_AGCLK_MASK) == 1;
	int i, ret;

	if (paused)
		clrbits_le32(pps + PPU_AGCLK, BIT(0));
	ret = smmu_wait(pps);
	if (ret)
		goto restore;
	clrsetbits_le32(pps + SMMU_ADDR, SMMU_ADDR_MASK,
			addr & SMMU_ADDR_MASK);
	if (write_data)
		for (i = words - 1; i >= 0; i--)
			writel(write_data[i], pps + SMMU_WDATA + i * sizeof(u32));
	clrsetbits_le32(pps + SMMU_CMD, SMMU_CMD_MASK,
			cmd);
	ret = smmu_wait(pps);
	if (!ret && read_data)
		for (i = 0; i < 4; i++)
			read_data[i] = readl(pps + SMMU_RDATA + (3 - i) * sizeof(u32));
restore:
	if (paused)
		setbits_le32(pps + PPU_AGCLK, BIT(0));
	return ret;
}

int zx279132_smmu0_write(void __iomem *pps, u32 addr, const u32 *data,
			 unsigned int words, u32 cmd)
{
	return smmu_access(pps, addr, data, words, cmd, NULL);
}

static int smmu_transfer(void __iomem *pps, u32 block, const u32 *data,
			 u32 *read_data)
{
	return smmu_access(pps, block << ERAM_BLOCK_SHIFT, data, 4,
			   data ? SMMU_WRITE : SMMU_READ, read_data);
}

static const u32 lan_protocol[16][4] = {
	{ 0x40024002, 0x14144002, 0x58181818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185010 },
	{ 0x50105818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58181818, 0x18181818 },
	{ 0x18185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x18185818 },
	{ 0x08085818, 0x48084002, 0x58180808, 0x48084808 },
	{ 0x54145414, 0x58185414, 0x58184014, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x48084808, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
	{ 0x58185818, 0x58185818, 0x58185818, 0x58185818 },
};

/* ZWRT zx279133_wan_proto_table (PON ingress port 0 / PON WAN port 6). */
static const u32 wan_protocol[16][4] = {
	{ 0x7c3c7c3c, 0x30307c3c, 0x70303030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307434 },
	{ 0x74347030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70303030, 0x30303030 },
	{ 0x30307030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x78387838, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x30307030 },
	{ 0x2c2c7030, 0x2c2c6022, 0x70302c2c, 0x6c2c6c2c },
	{ 0x70307030, 0x70307030, 0x70306030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x6c2c6c2c, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307030 },
	{ 0x70307030, 0x70307030, 0x70307030, 0x70307030 },
};

/* Called after shared NP/PPU table setup and before admitting LAN packets. */
int zx279132_direct_lan_route(void __iomem *nppt, void __iomem *pps,
			     unsigned int port)
{
	static const struct {
		u8 word;
		u32 value;
	} attrs[] = {
		{ 1, 0x0000088f }, { 10, 0x01f4000c }, { 13, 0x00008008 },
		{ 17, 0x0e014400 }, { 18, 0x000001f1 },
	};
	static const u16 cpu_types[] = { 0, 1, 128, 129 };
	static const u32 mf[4] = { 0, 0x0e014400, 0x000001f1, LAN_ATTR };
	static const u32 port_type[4] = { 0x00000040, 0, 0, BIT(31) };
	u32 cpu, dst, block, entry[4];
	unsigned int i;
	int ret;

	if (port < 2 || port > 4)
		return -EINVAL;
	ret = zx279132_spa_access(nppt, 0, 0, &cpu, true);
	if (ret)
		return ret;
	cpu = (cpu & ~GENMASK(23, 0)) | 0x463;
	ret = spa_write(nppt, 0, 0, cpu);
	if (ret)
		return ret;
	ret = spa_write(nppt, 0, 10, 0x01f4000c);
	if (ret)
		return ret;
	ret = zx279132_spa_access(nppt, 0, 0, &cpu, true);
	if (ret)
		return ret;
	ret = zx279132_spa_access(nppt, port, 0, &dst, true);
	if (ret)
		return ret;
	ret = spa_write(nppt, port, 0, (dst & ~GENMASK(23, 0)) |
			(cpu & GENMASK(23, 0)));
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(attrs); i++) {
		ret = spa_write(nppt, port, attrs[i].word, attrs[i].value);
		if (ret)
			return ret;
	}

	block = PROTOCOL_ERAM_BASE + port * ARRAY_SIZE(lan_protocol);
	for (i = 0; i < ARRAY_SIZE(lan_protocol); i++) {
		memcpy(entry, lan_protocol[i], sizeof(entry));
		/* Direct Ethernet protocol reasons 30 and 33. */
		if (i == 30 / 8)
			entry[(30 % 8) / 2] |= BIT(1);
		if (i == 33 / 8)
			entry[(33 % 8) / 2] |= BIT(17);
		ret = smmu_transfer(pps, block + i, entry, NULL);
		if (ret)
			return ret;
	}
	ret = spa_write(nppt, port, 19, LAN_ATTR);
	if (ret)
		return ret;
	ret = smmu_transfer(pps, MF_ERAM_BASE + port, mf, NULL);
	if (ret)
		return ret;
	ret = smmu_transfer(pps, MF_ERAM_BASE + port, NULL, entry);
	if (ret)
		return ret;
	ret = smmu_transfer(pps, PORT_TYPE_ERAM_BASE + port, port_type, NULL);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(cpu_types); i++) {
		ret = spa_write(nppt, 0x40, cpu_types[i], 0x00f7c000);
		if (ret)
			return ret;
	}
	/* ZWRT spa_pkt_type_runtime() multi_port && has_pon_port:
	 * PKT_TYPE[256,257,384,385] = 0x00f7daac (PC 6828 OMCI RX trampoline). */
	{
		static const u16 omci_types[] = { 256, 257, 384, 385 };

		for (i = 0; i < ARRAY_SIZE(omci_types); i++) {
			ret = spa_write(nppt, 0x40, omci_types[i], 0x00f7daac);
			if (ret)
				return ret;
		}
	}

	return 0;
}

/*
 * ZWRT zx279133_direct_port_bringup(0/6) + direct_port_mode_write(wan=true).
 * G7615 has_pon_port=true: port 0 is the PON ingress and port 6 is the PON
 * WAN.  The PPU consults their protocol tables, MF extension and SDT6 port
 * type when deciding CPU-originated broadcast/unknown-DA egress.  Leaving
 * them at the reset defaults sends broadcast frames down the wrong path.
 */
int zx279132_direct_wan_route(void __iomem *nppt, void __iomem *pps,
			      unsigned int port)
{
	static const u32 mf[4] = { 0, 0x0e014400, 0x000001f1, WAN_ATTR };
	static const u32 port_type[4] = { 0x00000040, 0, 0, 0 };
	u32 cpu, dst, block, entry[4];
	unsigned int i;
	int ret;

	if (port != 0 && port != 6)
		return -EINVAL;

	/* mf_port_startpc_copy(hw_port, 0): propagate CPU start PC 0x463. */
	ret = zx279132_spa_access(nppt, 0, 0, &cpu, true);
	if (ret)
		return ret;
	ret = zx279132_spa_access(nppt, port, 0, &dst, true);
	if (ret)
		return ret;
	ret = spa_write(nppt, port, 0, (dst & ~GENMASK(23, 0)) |
			(cpu & GENMASK(23, 0)));
	if (ret)
		return ret;

	/* direct_port_bringup SPA attributes. */
	ret = spa_write(nppt, port, 1, 0x0000088f);
	if (ret)
		return ret;
	ret = spa_write(nppt, port, 10, 0x01f4000c);
	if (ret)
		return ret;
	ret = spa_write(nppt, port, 13, 0x00008008);
	if (ret)
		return ret;
	ret = spa_write(nppt, port, 17, 0x0e014400);
	if (ret)
		return ret;
	ret = spa_write(nppt, port, 18, 0x000001f1);
	if (ret)
		return ret;

	/* direct_port_mode_write(wan=true): WAN proto table + iswanport attr. */
	block = PROTOCOL_ERAM_BASE + port * ARRAY_SIZE(wan_protocol);
	for (i = 0; i < ARRAY_SIZE(wan_protocol); i++) {
		memcpy(entry, wan_protocol[i], sizeof(entry));
		ret = smmu_transfer(pps, block + i, entry, NULL);
		if (ret)
			return ret;
	}
	ret = spa_write(nppt, port, 19, WAN_ATTR);
	if (ret)
		return ret;
	/* port 0 mirrors iswanport into SPA memory 14 (PON ingress companion). */
	if (port == 0) {
		ret = spa_write(nppt, 14, 19, WAN_ATTR);
		if (ret)
			return ret;
	}
	/* MF extension: WAN word 3 has no PORT_TYPE_LAN bit. */
	ret = smmu_transfer(pps, MF_ERAM_BASE + port, mf, NULL);
	if (ret)
		return ret;
	return smmu_transfer(pps, PORT_TYPE_ERAM_BASE + port, port_type, NULL);
}

/* SDT 1 and downstream SPA defaults after all internal LAN routes. */
int zx279132_lan_global_route(void __iomem *nppt, void __iomem *pps,
			      struct zx279132_lan_tm *state)
{
	u32 data[4];
	int ret;

	ret = smmu_transfer(pps, GLOBAL_ERAM_BASE, NULL, data);
	if (ret)
		return ret;
	/* ZWRT G7615 DTS: primary_hw_port=6 is the XMAC1 LAN1 path;
	 * PON is a separate WAN on hardware port 0. The reference initializes
	 * multi_wan_ports with the PON bit set, so the initial global WAN is 0
	 * even though this minimal U-Boot registers only the three other GE NICs.
	 * PON WAN means sdt_wan=pon_sdt_wan_port(default 0), down_port=0, and
	 * LAN-UP disabled. Keeping the no-WAN 0x3f flood here breaks CPU-originated
	 * broadcasts while still allowing offloaded ingress traffic to arrive.
	 */
	data[0] &= ~(GENMASK(29, 20) | GENMASK(13, 8));
	data[1] &= ~GENMASK(5, 0);
	data[3] &= ~(BIT(18) | BIT(28));
	clrbits_le32(nppt + 0x8000, GENMASK(11, 6) | BIT(27));
	/* ZX279132: clear global LAN-UP selection; OAM bits are not present. */
	clrbits_le32(nppt + 0x10, 0x107);
	ret = zx279132_uopc_apply_no_wan(nppt, state);
	if (ret)
		return ret;
	ret = smmu_transfer(pps, GLOBAL_ERAM_BASE, data, NULL);
	if (ret)
		return ret;

	/* One board-test readback to separate stale/failed indirect writes from
	 * an egress fault later in the PPU/NP path. Values are read from hardware.
	 */
	{
		u32 global[4], mf0[4], mf2[4], mf3[4], mf4[4], mf6[4];
		u32 pt0[4], pt2[4], pt3[4], pt4[4], pt6[4];
		u32 cpu_spa, lan_spa, pon_spa, cpu_attr, lan_attr, pon_attr;

		ret = smmu_transfer(pps, GLOBAL_ERAM_BASE, NULL, global);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, MF_ERAM_BASE + 0, NULL, mf0);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, MF_ERAM_BASE + 2, NULL, mf2);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, MF_ERAM_BASE + 3, NULL, mf3);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, MF_ERAM_BASE + 4, NULL, mf4);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, MF_ERAM_BASE + 6, NULL, mf6);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, PORT_TYPE_ERAM_BASE + 0, NULL, pt0);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, PORT_TYPE_ERAM_BASE + 2, NULL, pt2);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, PORT_TYPE_ERAM_BASE + 3, NULL, pt3);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, PORT_TYPE_ERAM_BASE + 4, NULL, pt4);
		if (ret)
			return ret;
		ret = smmu_transfer(pps, PORT_TYPE_ERAM_BASE + 6, NULL, pt6);
		if (ret)
			return ret;
		ret = zx279132_spa_access(nppt, 0, 0, &cpu_spa, true);
		if (ret)
			return ret;
		ret = zx279132_spa_access(nppt, 3, 0, &lan_spa, true);
		if (ret)
			return ret;
		ret = zx279132_spa_access(nppt, 6, 0, &pon_spa, true);
		if (ret)
			return ret;
		ret = zx279132_spa_access(nppt, 0, 19, &cpu_attr, true);
		if (ret)
			return ret;
		ret = zx279132_spa_access(nppt, 3, 19, &lan_attr, true);
		if (ret)
			return ret;
		ret = zx279132_spa_access(nppt, 6, 19, &pon_attr, true);
		if (ret)
			return ret;
		printf("[ROUTE-RB] glb=%08x/%08x/%08x/%08x npglb=%08x down=%08x "
		       "spa0=%08x/%08x spa3=%08x/%08x spa6=%08x/%08x "
		       "mf0=%08x mf2=%08x mf3=%08x mf4=%08x mf6=%08x "
		       "pt0=%08x pt2=%08x pt3=%08x pt4=%08x pt6=%08x\n",
		       global[0], global[1], global[2], global[3],
		       readl(nppt + 0x10), readl(nppt + 0x8000),
		       cpu_spa, cpu_attr, lan_spa, lan_attr, pon_spa, pon_attr,
		       mf0[3], mf2[3], mf3[3], mf4[3], mf6[3],
		       pt0[3], pt2[3], pt3[3], pt4[3], pt6[3]);
	}
	return 0;
}

static int wanid_set_mac(void __iomem *pps, unsigned int wanid, const u8 *mac)
{
	u32 data[4];
	int ret;

	ret = smmu_transfer(pps, WANID_ERAM_BASE + wanid, NULL, data);
	if (ret)
		return ret;
	data[2] = get_unaligned_be32(mac + 2);
	data[3] = (data[3] & ~GENMASK(15, 0)) | get_unaligned_be16(mac);
	return smmu_transfer(pps, WANID_ERAM_BASE + wanid, data, NULL);
}

static int wanid_set_cpu_macs(void __iomem *pps, const u8 *mac)
{
	u8 next_mac[ETH_ALEN];
	int i, ret;

	ret = wanid_set_mac(pps, 0, mac);
	if (ret)
		return ret;
	memcpy(next_mac, mac, sizeof(next_mac));
	for (i = ETH_ALEN - 1; i >= 0; i--) {
		if (++next_mac[i])
			break;
	}
	ret = wanid_set_mac(pps, 1, next_mac);
	if (ret)
		return ret;
	return wanid_set_mac(pps, 16, mac);
}

/* Run after SE table creation and microcode load, before port setup. */
int zx279132_ppu_tables_prepare(void __iomem *pps, const u8 *mac,
			       struct zx279132_ppu_tables *state)
{
	/* Direct multi-port defaults, no WAN and flat Q0. */
	u32 data[4] = { 0x00003f00, 0x01f30000, 0, 0x40905400 };
	int i, ret;

	clrbits_le32(pps + PPU_IKEY_AFULL, GENMASK(4, 0));
	ret = smmu_transfer(pps, GLOBAL_ERAM_BASE, data, NULL);
	if (ret)
		return ret;
	for (i = 0; i < WANID_COUNT; i++) {
		ret = smmu_transfer(pps, WANID_ERAM_BASE + i, NULL, data);
		if (ret)
			return ret;
		data[0] = (data[0] & ~GENMASK(15, 0)) | WANID_L3_MTU;
		ret = smmu_transfer(pps, WANID_ERAM_BASE + i, data, NULL);
		if (ret)
			return ret;
	}
	ret = wanid_set_cpu_macs(pps, mac);
	if (ret)
		return ret;

	(void)i;
	/*
	 * PPU_CLUSTER_ME_TABLE (0x90350..0x9038c) and PKT_TYPE_DETAIL (0x9045c)
	 * are ZX279133-only registers absent from ZX279132.
	 */
	state->prepared = true;
	return 0;
}

void zx279132_ppu_tables_restore(void __iomem *pps,
				 struct zx279132_ppu_tables *state)
{

	if (!state->prepared)
		return;
	state->prepared = false;
}

static int mf_port_attr_set(void __iomem *nppt, void __iomem *pps,
			    u8 port, u8 companion, u32 flags)
{
	u32 entry[4], attr;
	int ret;

	ret = zx279132_spa_access(nppt, port, 19, &attr, true);
	if (ret)
		return ret;
	attr |= flags;
	ret = spa_write(nppt, port, 19, attr);
	if (ret)
		return ret;
	ret = spa_write(nppt, companion, 19, attr);
	if (ret)
		return ret;
	ret = smmu_transfer(pps, MF_ERAM_BASE + port, NULL, entry);
	if (ret)
		return ret;
	entry[3] = attr;
	ret = smmu_transfer(pps, MF_ERAM_BASE + port, entry, NULL);
	if (ret)
		return ret;
	return smmu_transfer(pps, MF_ERAM_BASE + port, NULL, entry);
}

/* Shared MF startup precedes the selected direct-LAN port configuration. */
int zx279132_mf_prepare(void __iomem *nppt, void __iomem *pps)
{
	static const u8 companion[] = { 14, 1, 2, 3, 4, 10 };
	unsigned int port;
	int ret;

	for (port = 0; port < ARRAY_SIZE(companion); port++) {
		ret = mf_port_attr_set(nppt, pps, port, companion[port],
				       BIT(18) | (port == 0 ? BIT(17) : 0));
		if (ret)
			return ret;
	}

	/* CPU-originated IDM frames enter PPU logical port 15. */
	return mf_port_attr_set(nppt, pps, 15, 15, BIT(18));
}

#define SE_PLCR_CMD		0x58000
#define SE_PLCR_ADDR		0x58004
#define SE_PLCR_WDATA		0x58008
#define SE_PLCR_RDATA		0x5800c
#define SE_PLCR_AUTO_GATE	BIT(2)

static u32 se_plcr_access(void __iomem *pps, u32 addr, u32 value, bool read)
{
	bool gated = readl(pps + PPU_AGCLK) & SE_PLCR_AUTO_GATE;

	if (gated)
		clrbits_le32(pps + PPU_AGCLK, SE_PLCR_AUTO_GATE);
	writel(addr | (read ? BIT(31) : 0), pps + SE_PLCR_ADDR);
	if (!read)
		writel(value, pps + SE_PLCR_WDATA);
	writel(1, pps + SE_PLCR_CMD);
	if (read)
		value = readl(pps + SE_PLCR_RDATA);
	if (gated)
		setbits_le32(pps + PPU_AGCLK, SE_PLCR_AUTO_GATE);
	return value;
}

int zx279132_se_plcr_prepare(void __iomem *pps)
{
	static const struct {
		u32 addr;
		u32 value;
	} config[] = {
		{ 0x280017, 45056 }, { 0x280016, 3 }, { 0x280018, 62500 },
		{ 0x280015, 1 }, { 0x30000e, 24 }, { 0x300010, 8000 },
		{ 0x28001f, 16000 }, { 0x280014, 33000 },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(config); i++)
		se_plcr_access(pps, config[i].addr, config[i].value, false);
	for (i = 0; i < 20; i++) {
		if (se_plcr_access(pps, 0x30000f, 0, true) & BIT(0))
			return 0;
	}
	return -ETIMEDOUT;
}

#define SPA_TPID_BASE 0x8284
#define SPA_TRAP_ETH_TYPE 0x82e4
#define SPA_ONU_MAC_BASE 0x8300
#define SPA_TRAP_DMAC_BASE 0x8398
#define SPA_MAC_STRIDE 8

static void spa_set_addr(void __iomem *slot, const u8 *addr)
{
	writel(addr ? get_unaligned_be32(addr + 2) : U32_MAX, slot);
	clrsetbits_le32(slot + 4, GENMASK(15, 0),
			addr ? get_unaligned_be16(addr) : 0x7fff);
}

/*
 * ZWRT zx279133_np_set_global_wan_port() with the chosen GE port as the
 * management WAN: SDT1 m_wanport0/down_port + NPPT_GLB LAN-UP bits.
 * Required on ZX279132 multi-port silicon before packets can egress.
 */
int zx279132_np_set_active_port(void __iomem *nppt, void __iomem *pps,
				unsigned int hw_port)
{
	u32 data[4];
	u32 reg;

	(void)hw_port;
	/* G7615 has no PON/WAN port: ZWRT's get_active_wan_port() returns
	 * WAN_PORT_NONE (0xff), so set_global_wan_port() takes the no_wan
	 * path -- sdt_wan = down_port = 0x3f (flood to all UNI ports) and
	 * lan_up_en off. Using a single hw_port here makes CPU-originated
	 * broadcast ARP fail to egress (unicast still works). */
	if (smmu_transfer(pps, GLOBAL_ERAM_BASE, NULL, data))
		return -EIO;
	data[0] &= ~(GENMASK(29, 20) | GENMASK(13, 8));
	/* ZWRT pon_wan path: sdt_wan = 0 */
	data[1] &= ~GENMASK(5, 0);
	/* Flat Q0: QoS / MAC-policer gates off. */
	((u8 *)data)[14] &= ~0x04U;
	((u8 *)data)[15] &= ~0x10U;
	if (smmu_transfer(pps, GLOBAL_ERAM_BASE, data, NULL))
		return -EIO;

	reg = readl(nppt + 0x8000);
	/* ZWRT pon_wan path: down_port = 0 */
	writel(reg & ~(GENMASK(11, 6) | BIT(27)), nppt + 0x8000);

	/* ZWRT: lan_up_en (BIT(3)) stays clear on PON WAN. */
	reg = readl(nppt + 0x10);
	reg &= ~(0x107U | BIT(3));
	writel(reg, nppt + 0x10);
	return 0;
}

int zx279132_lan_set_cpu_mac(void __iomem *nppt, void __iomem *pps, const u8 *mac)
{
	int ret = wanid_set_cpu_macs(pps, mac);

	if (!ret)
		spa_set_addr(nppt + SPA_ONU_MAC_BASE, mac);
	return ret;
}

static int spa_update(void __iomem *nppt, u32 mem, u32 word, u32 mask, u32 bits)
{
	u32 value;
	int ret;

	ret = zx279132_spa_access(nppt, mem, word, &value, true);
	if (ret)
		return ret;
	return spa_write(nppt, mem, word, (value & ~mask) | bits);
}

int zx279132_spa_prepare(void __iomem *nppt, const u8 *mac,
			 struct zx279132_spa_state *state)
{
	static const u32 tpid[] = {
		0x88a88100, 0x92009100, 0x07020701, 0x81000703,
	};
	unsigned int i;
	int ret;

	for (i = 0; i < ARRAY_SIZE(state->tpid); i++)
		state->tpid[i] = readl(nppt + SPA_TPID_BASE + 4 * i);
	for (i = 0; i < ARRAY_SIZE(state->trap_ethtype); i++)
		state->trap_ethtype[i] = readl(nppt + SPA_TRAP_ETH_TYPE + 4 * i);
	for (i = 0; i < ARRAY_SIZE(state->onu_mac); i++)
		state->onu_mac[i] = readl(nppt + SPA_ONU_MAC_BASE + 4 * i);
	for (i = 0; i < ARRAY_SIZE(state->trap_mac); i++)
		state->trap_mac[i] = readl(nppt + SPA_TRAP_DMAC_BASE + 4 * i);
	state->crc_mode = readl(nppt + 0x8000);
	state->prepared = true;

	for (i = 0; i < ARRAY_SIZE(tpid); i++)
		writel(tpid[i], nppt + SPA_TPID_BASE + 4 * i);
	for (i = 0; i < 3; i++)
		writel(0, nppt + SPA_TRAP_ETH_TYPE + 4 * i);
	for (i = 0; i < 16; i++)
		spa_set_addr(nppt + SPA_ONU_MAC_BASE + SPA_MAC_STRIDE * i, NULL);
	spa_set_addr(nppt + SPA_ONU_MAC_BASE, mac);
	for (i = 0; i < 4; i++)
		spa_set_addr(nppt + SPA_TRAP_DMAC_BASE + SPA_MAC_STRIDE * i, NULL);
	clrsetbits_le32(nppt + 0x8000, GENMASK(19, 12) | BIT(27), 7 << 12);

	for (i = 0; i < 64; i++) {
		u32 attr8 = (i == 10 || i == 12 || i == 14) ? 6 : 7;

		ret = spa_update(nppt, i, 10, GENMASK(27, 0), 0x0a00000c);
		if (ret)
			goto restore;
		ret = spa_update(nppt, i, 1, GENMASK(11, 0), attr8 | (0x111 << 3));
		if (ret)
			goto restore;
		ret = spa_update(nppt, i, 13, GENMASK(23, 0), 0x8008);
		if (ret)
			goto restore;
	}
	ret = spa_update(nppt, 15, 13, GENMASK(23, 0), 0x8008);
	if (ret)
		goto restore;
	for (i = 49; i < 55; i++) {
		ret = spa_update(nppt, i, 0, GENMASK(23, 21), 7 << 21);
		if (ret)
			goto restore;
	}
	return 0;
restore:
	zx279132_spa_restore(nppt, state);
	return ret;
}

/* Restore MMIO after packet admission has been stopped. Indirect tables are
 * reconstructed on the next cold initialization, as in ZWRT's SPA restore.
 */
void zx279132_spa_restore(void __iomem *nppt, struct zx279132_spa_state *state)
{
	unsigned int i;

	if (!state->prepared)
		return;
	for (i = 0; i < ARRAY_SIZE(state->tpid); i++)
		writel(state->tpid[i], nppt + SPA_TPID_BASE + 4 * i);
	for (i = 0; i < ARRAY_SIZE(state->trap_ethtype); i++)
		writel(state->trap_ethtype[i], nppt + SPA_TRAP_ETH_TYPE + 4 * i);
	for (i = 0; i < ARRAY_SIZE(state->onu_mac); i++)
		writel(state->onu_mac[i], nppt + SPA_ONU_MAC_BASE + 4 * i);
	for (i = 0; i < ARRAY_SIZE(state->trap_mac); i++)
		writel(state->trap_mac[i], nppt + SPA_TRAP_DMAC_BASE + 4 * i);
	writel(state->crc_mode, nppt + 0x8000);
	state->prepared = false;
}
