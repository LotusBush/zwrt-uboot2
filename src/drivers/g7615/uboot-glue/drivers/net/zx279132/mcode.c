// SPDX-License-Identifier: GPL-2.0-only
/* ZX279132 native PPU image loader, adapted from ZWRT zx279132-np.c. */

#include <asm/io.h>
#include <asm/unaligned.h>
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/iopoll.h>
#include <u-boot/crc.h>
#include <malloc.h>
#include <env.h>
#include <vsprintf.h>
#include "zx279132.h"

#define MCODE_SIZE		103456
#define MCODE_CRC32		0xef1d7647
#define MCODE_MAGIC		0xffffaaaa
#define MCODE_SLOTS		12288
#define MCODE_HEADER		16
#define MCODE_TAIL_SLOTS	80
#define MCODE_TAIL_PC		(MCODE_SLOTS - MCODE_TAIL_SLOTS)
#define MCODE_TAG_OFFSET	(MCODE_HEADER + MCODE_SLOTS * 8)
#define TAG_PACKET		0xbdbdbdbd
#define TAG_DUP			0xcccccccc
#define TAG_VERSION		0xaaaaaaaa
#define TAG_PORT_FLOW		0xbbbbbbbb
#define TAG_SKIP		0xdddddddd

#define PPU_AGCLK		0x001c
#define PPU_CORE_AGCLK		BIT(3)
#define PPU_REORDER_AGCLK	BIT(12)
#define PPU_CLUSTER_PC		0x90d00
#define PPU_CLUSTER_RDY		0x90d04
#define PPU_INST_LO		0x90d0c
#define PPU_INST_HI		0x90d10
#define PPU_IKEY_AFULL		0x9043c
#define PPU_DUP_RDY		0x800d0
#define PPU_DUP_INDEX		0x800d4
#define PPU_DUP_DATA		0x800d8
#define PPU_TIMEOUT_US		1000

static int g_php = 6;
void zx279132_set_primary_hw_port(int v) { g_php = v; }
int zx279132_get_primary_hw_port(void) { return g_php; }

static int ppu_write_block(void __iomem *pps, u32 pc, const u8 *data)
{
	u32 status;
	int i, ret;

	ret = readl_poll_sleep_timeout(pps + PPU_CLUSTER_RDY, status,
				 status & BIT(0), 1, PPU_TIMEOUT_US);
	if (ret)
		return ret;
	for (i = 0; i < 4; i++) {
		writel(get_unaligned_be32(data + 8 * i + 4),
		       pps + PPU_INST_LO + 8 * i);
		clrsetbits_le32(pps + PPU_INST_HI + 8 * i, GENMASK(26, 0),
				get_unaligned_be32(data + 8 * i));
	}
	clrsetbits_le32(pps + PPU_CLUSTER_PC, GENMASK(12, 0), pc >> 2);
	return readl_poll_sleep_timeout(pps + PPU_CLUSTER_PC, status,
				  status & BIT(0), 1, PPU_TIMEOUT_US);
}

static int ppu_write_verified(void __iomem *pps, u32 pc, const u64 *inst)
{
	u8 data[32];
	u32 status;
	unsigned int i;
	int ret;

	for (i = 0; i < 4; i++)
		put_unaligned_be64(inst[i], data + 8 * i);
	ret = ppu_write_block(pps, pc, data);
	if (ret)
		return ret;
	ret = readl_poll_sleep_timeout(pps + PPU_CLUSTER_RDY, status,
				      status & BIT(0), 1, PPU_TIMEOUT_US);
	if (ret)
		return ret;
	clrsetbits_le32(pps + PPU_CLUSTER_PC, GENMASK(12, 0), BIT(12) | (pc >> 2));
	ret = readl_poll_sleep_timeout(pps + PPU_CLUSTER_PC, status,
				      status & BIT(0), 1, PPU_TIMEOUT_US);
	if (ret)
		return ret;
	for (i = 0; i < 4; i++) {
		u64 actual = (u64)(readl(pps + 0x90d5c + 8 * i) & GENMASK(26, 0)) << 32;

		actual |= readl(pps + 0x90d58 + 8 * i);
		if (actual != inst[i])
			return -EIO;
	}
	return 0;
}

/* ZWRT direct multi-port instruction patches, with PON disabled. */
static int ppu_multi_port_patch(void __iomem *pps, const u8 *image)
{
	static const u64 sg351_pppoe_tramp[8] = {
		0x001080000000001fULL, /* 6856: SPR[2] = 0 (IPv4 / 4in6 default) */
		0x0290d70780016041ULL, /* 6857: if WANID.tun_4in6 == 2 (decap->v4) -> 6859 */
		0x0100800004002867ULL, /* 6858: if SPR[10][3] == 0 (single-pass IPv6) SPR[2]=2 */
		0x0290230680014041ULL, /* 6859: if WANID.pppoe == 2 (POP)  -> PC 1098 */
		0x0290230680036021ULL, /* 6860: if WANID.pppoe == 1 (PUSH) -> PC 1115 */
		0x01080d6701940520ULL, /* 6861: else -> PC 808 */
		0x0000000000000000ULL, /* 6862: pad */
		0x0000000000000000ULL, /* 6863: pad */
	};
	static const u64 sg351_v4_up_prep_tramp[4] = {
		0x0503c13000000525ULL, /* SPR[15][5:0] = fast[20][5:0] */
		0x050401300000052fULL, /* SPR[16][15:0] = fast[20..21] (gemport) */
		0x0103c00000004d25ULL, /* Active-Low (== OEM PC 159): fast[29] BIT(1)==0 -> SPR[15]=0 */
		0x01080d4c014e8520ULL, /* -> PC 669 */
	};
	static const u64 sg351_v6_up_prep_tramp[4] = {
		0x0503c0d800000525ULL, /* SPR[15][5:0] = SPR[27][5:0] */
		0x050400d80000052fULL, /* SPR[16][15:0] = SPR[27][15:0] (gemport) */
		0x0103c00000002525ULL, /* Active-Low: SPR[9] BIT(9)==0 -> SPR[15]=0 */
		0x01080d4e06d10520ULL, /* -> PC 3490 */
	};
	static const u64 sg351_up_egress_tramp[4] = {
		0x02900a7800054007ULL, /* if SPR[15] == 0 -> PC 362 (TM USCH/UOPC) */
		0x010801a608e05820ULL, /* else original PC 843 -> PC 4544 / PC 844 */
		0x0000000000000000ULL,
		0x0000000000000000ULL,
	};
	static const u64 sg351_pppoe_pop_proto_tramp[4] = {
		0x0290221000020007ULL, /* 6816: if SPR[2].0 == 0 -> PC 1104 (0x0800) */
		0x0100c10dba00052fULL, /* 6817: IPv6: SPR[3][15:0] = 0x86dd */
		0x01080d5182280520ULL, /* 6818: -> PC 1104 (NOP before ST_PKT) */
		0x0000000000000000ULL, /* 6819: pad */
	};
	static const u64 sg351_pppoe_proto_tramp[4] = {
		0x0290d5078004c021ULL, /* 6820: if WANID.tun_4in6 == 1 -> PC 6822 */
		0x0290221000068007ULL, /* 6821: if SPR[2].0 == 0 -> PC 1140 (0x0021) */
		0x0107c000ae00052fULL, /* 6822: IPv6 / 4in6: SPR[31][15:0] = 0x0057 */
		0x01080d54023a0520ULL, /* 6823: -> PC 1140 */
	};
	static const u64 sg351_pppoe_ret_tramp[4] = {
		0x0290181000050007ULL, /* 6824: if SPR[2] == 0 -> PC 808 (IPv4 / 4in6) */
		0x0290181000050047ULL, /* 6825: if SPR[2] == 2 -> PC 808 (single-pass IPv6) */
		0x050180a400000527ULL, /* 6826: Pass-2 IPv6: displaced PC 3579 (SPR[6]=SPR[20].2) */
		0x01080d5606fe0520ULL, /* 6827: -> PC 3580 */
	};
	static const u64 sg351_v6_pppoe_tramp[8] = {
		0x0100800002000527ULL, /* 6840: SPR[2].0 = 1 (IPv6 caller at PC 3579) */
		0x0290230680014041ULL, /* 6841: if WANID.pppoe == 2 (POP)  -> PC 1098 */
		0x0290230680036021ULL, /* 6842: if WANID.pppoe == 1 (PUSH) -> PC 1115 */
		0x050180a400000527ULL, /* 6843: displaced PC 3579: SPR[6] = SPR[20].2 */
		0x01080d5e86fe0520ULL, /* 6844: -> PC 3580 */
		0x0000000000000000ULL, /* 6845: pad */
		0x0000000000000000ULL, /* 6846: pad */
		0x0000000000000000ULL, /* 6847: pad */
	};
	u64 sg351_xmac0_ctrl_tramp[8] = {
		0x0700c00018580523ULL, /* 6848: LD_META SPR[3] <- meta[0x1858] (PC 5) */
		0x0000000000000000ULL, /* 6849: NOP (PC 6) */
		0x0100f40000000525ULL | ((u64)(g_php & 0x3f) << 25),
				       /* 6850: MOVI SPR[3][31:26] <- primary_hw_port (5 or 6) */
		0x0000000000000000ULL, /* 6851: NOP (PC 8) */
		0x040000180000059bULL, /* 6852: ST_META meta[0x1858] <- SPR[3] (PC 9) */
		0x01080d6301188520ULL, /* 6853: JMP -> PC 561 (direct UNI entry) */
		0x0000000000000000ULL, /* 6854: pad */
		0x0000000000000000ULL, /* 6855: pad */
	};
	/*
	 * D-14 v2 @ PC 8192..8207 (hook PC 612 My-MAC==1: 622 -> 8192,
	 * releasing legacy D-14 v1 PC 7024..7031 back to the <8192 IDLE pool):
	 * Direct multi-port L3/PPPoE-only LAN ingress SMAC upload PLCR
	 * (CALL 2450, buckets 0x414+slot). By hooking PC 612 yes_pc (My-MAC==1)
	 * instead of PC 606 no_pc, pure L2 bridged LAN<->LAN traffic (My-MAC==0)
	 * never touches CALL 2450 (fixing Issue #39), while L3/PPPoE WAN-bound
	 * traffic re-queries SDT 9 after PC 609 (SDT 4) overwrote RES[4..7].
	 * Zero CBR and zero 0x533/0x30..0x33 -> native on ZX279132 & ZX279132.
	 */
	static const u64 sg351_mac_up_plcr_v2_tramp[16] = {
		0x0108100081375f40ULL, /* 8192: if !mac_global (SPR[23][26]==0) -> PC 622 */
		0x0108100101373220ULL, /* 8193: if iswanport  (SPR[12][17]==1)  -> PC 622 */
		0x0010c0000000001fULL, /* 8194: MOVI SPR[3] <- 0 (OEM PC 598) */
		0x0500c09c00005a0bULL, /* 8195: copy SPR[3][11:0] <- SPR[19] VID if vid_en (PC 599) */
		0x0000000000000000ULL, /* 8196: NOP (1-cycle RAW guard; OEM PC 600) */
		0x0550001800000521ULL, /* 8197: copy KEY[0..1] <- SPR[3][15:0] (OEM PC 601) */
		0x07502000080c0525ULL, /* 8198: LD KEY[2..7] <- PKT[L2+6] SA MAC (OEM PC 602) */
		0x0018000120800004ULL, /* 8199: ZCAM SDT 9 lookup -> RES[4..7] (OEM PC 603) */
		0x0108100481374be0ULL, /* 8200: if SDT 9 miss (!RES[4][31]) -> PC 622 */
		0x0502012fc0000520ULL, /* 8201: SPR[8][0] <- RES[5][31] (upload_limit; OEM PC 82) */
		0x0000000000000000ULL, /* 8202: NOP (1-cycle RAW guard; OEM PC 83) */
		0x0110000004c91800ULL, /* 8203: CALL 2450 if SPR[8][0]==1 (SMAC PLCR 0x414+slot) */
		0x0102000000000520ULL, /* 8204: MOVI SPR[8][0] <- 0 (clean state) */
		0x0108100701370520ULL, /* 8205: JMP -> PC 622 (L3/PPPoE entry) */
		0x0000000000000000ULL, /* 8206: pad */
		0x0000000000000000ULL, /* 8207: pad */
	};
	u64 block[4];
	unsigned int i;
	int ret;

	if (get_unaligned_be64(image + MCODE_HEADER + 5 * 8) !=
		    0x0700c00018580523ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 7 * 8) !=
		    0x0100f4000a000525ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 9 * 8) !=
		    0x040000180000059bULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 606 * 8) !=
		    0x0108012f88114bc0ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 607 * 8) !=
		    0x0290128c00144127ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 612 * 8) !=
		    0x0108013281372840ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 668 * 8) !=
		    0x0503c13000000525ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 807 * 8) !=
		    0x0290230680014041ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 843 * 8) !=
		    0x010801a608e05820ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 1103 * 8) !=
		    0x0100c10dba00286fULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 1114 * 8) !=
		    0x0108022d81940520ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 1138 * 8) !=
		    0x0107c000ae00286fULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 1144 * 8) !=
		    0x0108023c80918520ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 3489 * 8) !=
		    0x0503c0d800000525ULL ||
	    get_unaligned_be64(image + MCODE_HEADER + 3579 * 8) !=
		    0x050180a400000527ULL)
		return -ESTALE;

	ret = ppu_write_verified(pps, 6804, sg351_v4_up_prep_tramp);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6808, sg351_v6_up_prep_tramp);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6812, sg351_up_egress_tramp);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6816, sg351_pppoe_pop_proto_tramp);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6820, sg351_pppoe_proto_tramp);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6824, sg351_pppoe_ret_tramp);
	if (ret)
		return ret;
	{
		/* ZWRT sg351_pppoe_prepare: has_pon_port => PKT_TYPE[256,257,384,385]
		 * (0x00f7daac) points here; downstream PON OMCI RX handler. */
		static const u64 sg351_omci_rx_tramp[12] = {
			0x0701400018280523ULL, /* 6828: LD_META SPR[5]  <- meta[0x1828] */
			0x0707800018100523ULL, /* 6829: LD_META SPR[30] <- meta[0x1810] */
			0x0704000018580523ULL, /* 6830: LD_META SPR[16] <- meta[0x1858] */
			0x010144001e000525ULL, /* 6831: MOVI SPR[5][2+:6]  <- 0x0f (CPU) */
			0x01078e0334000528ULL, /* 6832: MOVI SPR[30][7+:9] <- 0x19a (Q7) */
			0x0000000000000000ULL, /* 6833: NOP */
			0x040000280000029bULL, /* 6834: ST_META meta[0x1828] <- SPR[5] */
			0x040000f00000011bULL, /* 6835: ST_META meta[0x1810] <- SPR[30] */
			0x0400008000000799ULL, /* 6836: ST_META meta[0x1878] <- SPR[16] */
			0x0018000000000000ULL, /* 6837: COMMIT_EOP */
			0x0000000000000000ULL, /* 6838: pad */
			0x0000000000000000ULL, /* 6839: pad */
		};

		ret = ppu_write_verified(pps, 6828, &sg351_omci_rx_tramp[0]);
		if (ret)
			return ret;
		ret = ppu_write_verified(pps, 6832, &sg351_omci_rx_tramp[4]);
		if (ret)
			return ret;
		ret = ppu_write_verified(pps, 6836, &sg351_omci_rx_tramp[8]);
		if (ret)
			return ret;
	}
	ret = ppu_write_verified(pps, 6840, &sg351_v6_pppoe_tramp[0]);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6844, &sg351_v6_pppoe_tramp[4]);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6848, &sg351_xmac0_ctrl_tramp[0]);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6852, &sg351_xmac0_ctrl_tramp[4]);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6856, &sg351_pppoe_tramp[0]);
	if (ret)
		return ret;
	ret = ppu_write_verified(pps, 6860, &sg351_pppoe_tramp[4]);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(sg351_mac_up_plcr_v2_tramp); i++) {
		if (get_unaligned_be64(image + MCODE_HEADER + (8192U + i) * 8) !=
		    0x0018000000000040ULL)
			return -ESTALE;
	}
	for (i = 0; i < ARRAY_SIZE(sg351_mac_up_plcr_v2_tramp); i += 4) {
		ret = ppu_write_verified(pps, 8192U + i,
					      &sg351_mac_up_plcr_v2_tramp[i]);
		if (ret)
			return ret;
	}

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (604 + i) * 8);
	/* PC 606: no_pc -> 607, yes_pc -> 1145 (RES[4][30] sa_drop; PC 605 punts roam) */
	block[2] = 0x0108012f823ccbc0ULL;
	ret = ppu_write_verified(pps, 604, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (612 + i) * 8);
	/* PC 612: My-MAC==1 -> 8192 (D-14 v2 L3/PPPoE upload PLCR), no -> 613 */
	block[0] = 0x0108013290002840ULL;
	ret = ppu_write_verified(pps, 612, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (804 + i) * 8);
	block[3] = 0x010801940d640520ULL;
	ret = ppu_write_verified(pps, 804, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (1100 + i) * 8);
	block[3] = 0x010802280d500520ULL;
	ret = ppu_write_verified(pps, 1100, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (1112 + i) * 8);
	block[2] = 0x0108022d8d540520ULL;
	ret = ppu_write_verified(pps, 1112, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (1136 + i) * 8);
	block[2] = 0x010802398d520520ULL;
	ret = ppu_write_verified(pps, 1136, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (1144 + i) * 8);
	block[0] = 0x0108023c8d540520ULL;
	ret = ppu_write_verified(pps, 1144, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (668 + i) * 8);
	block[0] = 0x0108014e8d4a0520ULL;
	ret = ppu_write_verified(pps, 668, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (3488 + i) * 8);
	block[1] = 0x010806d10d4c0520ULL;
	ret = ppu_write_verified(pps, 3488, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (3576 + i) * 8);
	block[3] = 0x010806fe0d5c0520ULL;
	ret = ppu_write_verified(pps, 3576, block);
	if (ret)
		return ret;

	for (i = 0; i < 4; i++)
		block[i] = get_unaligned_be64(image + MCODE_HEADER + (840 + i) * 8);
	block[3] = 0x010801a60d4e0520ULL;
	return ppu_write_verified(pps, 840, block);
}

static int ppu_write_dup(void __iomem *pps, u32 index, u32 value)
{
	u32 gate = readl(pps + PPU_AGCLK);
	u32 status;
	int ret;

	if (gate & PPU_REORDER_AGCLK)
		writel(gate & ~PPU_REORDER_AGCLK, pps + PPU_AGCLK);
	ret = readl_poll_sleep_timeout(pps + PPU_DUP_RDY, status,
				 status & BIT(0), 1, PPU_TIMEOUT_US);
	if (!ret) {
		clrsetbits_le32(pps + PPU_DUP_DATA, GENMASK(23, 0), value);
		clrsetbits_le32(pps + PPU_DUP_INDEX, GENMASK(6, 0), index);
	}
	if (gate & PPU_REORDER_AGCLK)
		writel(gate, pps + PPU_AGCLK);
	return ret;
}

static int ppu_walk_tags(void __iomem *nppt, void __iomem *pps,
			 const u8 *image, size_t size, bool load)
{
	unsigned int packet = 0;
	bool version = false;
	size_t offset = MCODE_TAG_OFFSET;

	while (offset < size) {
		u32 tag, value, index, entry;
		int ret = 0;

		if (size - offset < 8)
			return -EINVAL;
		tag = get_unaligned_be32(image + offset);
		value = get_unaligned_be32(image + offset + 4);
		offset += 8;
		switch (tag) {
		case TAG_PACKET:
			if (packet >= 512)
				return -EINVAL;
			entry = 0;
			if (value & BIT(25))
				entry = (value & 0x3fff) | (((value >> 16) & 0x3f) << 14) |
					(((value >> 22) & 7) << 20) | BIT(23);
			if (load)
				ret = zx279132_spa_access(nppt, 64, packet, &entry, false);
			packet++;
			break;
		case TAG_DUP:
			index = value >> 24;
			if (index > 127)
				return -EINVAL;
			entry = value & BIT(23);
			if (entry)
				entry |= (value & BIT(22)) | ((value & 0xffff) << 6) |
					 ((value >> 16) & 0x3f);
			if (load)
				ret = ppu_write_dup(pps, index, entry);
			break;
		case TAG_PORT_FLOW:
			index = value >> 26;
			if (!load || !(value & BIT(25)) || index == 62)
				break;
			ret = zx279132_spa_access(nppt, index, 0, &entry, true);
			if (ret)
				break;
			entry = (entry & ~GENMASK(23, 0)) | ((value & 0x3fff) << 1) |
				(((value >> 16) & 0x3f) << 15) | (((value >> 22) & 7) << 21) |
				BIT(0);
			ret = zx279132_spa_access(nppt, index, 0, &entry, false);
			break;
		case TAG_VERSION:
			if (size - offset < 8 || version || value != 0x10001 ||
			    get_unaligned_be32(image + offset) != 1)
				return -EINVAL;
			version = true;
			offset += 8;
			break;
		case TAG_SKIP:
			if (size - offset < 16)
				return -EINVAL;
			offset += 16;
			break;
		default:
			return -EINVAL;
		}
		if (ret)
			return ret;
	}

	return packet == 512 && version ? 0 : -EINVAL;
}


/*
 * ZX279132 PPU runtime translation of the unified mcode image:
 *  - ZX279132 silicon lacks ZX279133's fused direct-SMMU0 opcode
 *    0x0018_06xx_YYYY_0533 (57 sites) and second response bank 0x30..0x33.
 *  - 54 of 57 sites have a literal NOP at PC-1 and zero branch targets hitting
 *    PC, so they expand in-place to ZX279132-native 2-instruction lookup:
 *      PC-1: 0x0540_0000_0000_0523 | (src << 35)  (KEY[0..3] <- SPR[src])
 *      PC:   0x0018_0000_0000_0002 | (sdt << 30) | (b29 << 29) | (off << 22)
 *  - The remaining 3 sites (PC 2039, 3719, 3770) branch to 4-slot trampolines
 *    in the standard adaptation zone PC 6864..6895 (< 8192).
 *  - All b3=1 (0x533) / BIT(25)=1 (0x0002) lookups and their 0x30..0x33
 *    consumers (0x06, 0x0400, 0x050, 0x028/0x029) remap to native 0x20..0x23.
 */
#define SE_TRAMP_SLOTS		4
static int zx279132_ppu_translate_mcode(u8 *img, u32 first,
					u64 tramp[ZX279132_PPU_SE_TRAMP_MAX][4],
					unsigned int mask)
{
	unsigned int pc, tramps = 0;

	for (pc = 0; pc < first; pc++) {
		u64 w = get_unaligned_be64(img + MCODE_HEADER + pc * 8);

		if ((mask & BIT(0)) && (w >> 48) == 0x0018 && (w & 0xfffULL) == 0x533ULL) {
			u64 src = (w >> 35) & 0x1fULL;
			u64 mid = (w >> 16) & 0xffffULL;
			u64 sdt = (mid >> 5) & 0x7fULL;
			u64 b29 = (mid >> 4) & 1ULL;
			u64 off = mid & 7ULL;
			u64 key_load = 0x0540000000000523ULL | (src << 35);
			u64 se_dir = 0x0018000000000002ULL |
				     (sdt << 30) | (b29 << 29) | (off << 22);
			u64 prev = pc > 0 ?
				get_unaligned_be64(img + MCODE_HEADER +
						   (pc - 1) * 8) : ~0ULL;

			if (pc > 0 && !prev) {
				put_unaligned_be64(key_load, img + MCODE_HEADER +
						    (pc - 1) * 8);
				put_unaligned_be64(se_dir, img + MCODE_HEADER +
						    pc * 8);
			} else {
				u32 tpc;
				u64 *blk;

				if (tramps >= ZX279132_PPU_SE_TRAMP_MAX)
					return -ENOSPC;
				tpc = ZX279132_PPU_SE_TRAMP_PC +
				      SE_TRAMP_SLOTS * tramps;
				blk = tramp[tramps];
				blk[0] = key_load;
				blk[1] = se_dir;
				blk[2] = 0x0108000000000520ULL |
					 ((u64)(tpc + 3) << 31) |
					 ((u64)(pc + 1) << 15);
				blk[3] = 0;
				put_unaligned_be64(0x0108000000000520ULL |
						   ((u64)(pc + 1) << 31) |
						   ((u64)tpc << 15),
						   img + MCODE_HEADER + pc * 8);
				tramps++;
			}
		} else if ((mask & BIT(1)) && (w >> 48) == 0x0018 && (w & 0xfffULL) == 0x002ULL &&
			   (w & BIT_ULL(25))) {
			w &= ~BIT_ULL(25);
			put_unaligned_be64(w, img + MCODE_HEADER + pc * 8);
		} else if ((mask & BIT(2)) && (w >> 56) == 0x06 &&
			   ((w >> 24) & 0xffULL) >= 0x30 &&
			   ((w >> 24) & 0xffULL) <= 0x33) {
			w -= 0x10ULL << 24;
			put_unaligned_be64(w, img + MCODE_HEADER + pc * 8);
		} else if ((mask & BIT(3)) && (w >> 48) == 0x0400 &&
			   ((w >> 32) & 0xfffULL) >= 0x180 &&
			   ((w >> 32) & 0xfffULL) <= 0x19f) {
			w -= 0x80ULL << 32;
			put_unaligned_be64(w, img + MCODE_HEADER + pc * 8);
		} else if ((mask & BIT(4)) && (w >> 52) == 0x050 &&
			   ((w >> 35) & 0x3fULL) >= 0x30 &&
			   ((w >> 35) & 0x3fULL) <= 0x33) {
			w -= 0x10ULL << 35;
			put_unaligned_be64(w, img + MCODE_HEADER + pc * 8);
		} else if ((mask & BIT(5)) && ((w >> 52) == 0x028 || (w >> 52) == 0x029) &&
			   ((w >> 35) & 0x3fULL) >= 0x30 &&
			   ((w >> 35) & 0x3fULL) <= 0x33) {
			w -= 0x10ULL << 35;
			put_unaligned_be64(w, img + MCODE_HEADER + pc * 8);
		}
	}
	return tramps;
}


/* Read back a 4-instruction PPU block using the calibrated read window. */
int zx279132_ppu_read_block(void __iomem *pps, u32 pc, u64 inst[4])
{
	u32 gate = readl(pps + PPU_AGCLK);
	u32 status;
	unsigned int i;
	int ret;

	if (gate & PPU_CORE_AGCLK)
		writel(gate & ~PPU_CORE_AGCLK, pps + PPU_AGCLK);
	clrsetbits_le32(pps + PPU_CLUSTER_PC, GENMASK(12, 0), BIT(12) | (pc >> 2));
	ret = readl_poll_sleep_timeout(pps + PPU_CLUSTER_PC, status,
				       status & BIT(0), 1, PPU_TIMEOUT_US);
	if (!ret) {
		for (i = 0; i < 4; i++)
			inst[i] = (u64)(readl(pps + 0x90d5c + 8 * i) &
					GENMASK(26, 0)) << 32 |
				  readl(pps + 0x90d58 + 8 * i);
	}
	writel(gate, pps + PPU_AGCLK);
	return ret;
}

/*
 * ZWRT 406 patch zx279133_ppu_sqm_ext_prepare: for the unified mcode
 * (crc 0xef1d7647), install the SQM D-07 hook at PC 10800..10807.  This
 * hook selects the egress queue/port from SPR[28]/SPR[29]; without it
 * CPU-injected broadcast frames take the wrong egress path and never
 * reach the wire.  Mirrors ZWRT exactly (unconditional for this mcode).
 */
#define ZX279132_PPU_SQM_D07_PC		10800U
#define ZX279132_PPU_PC2334_ORIG	0x050640e680008524ULL
#define ZX279132_PPU_PC2334_HOOK	0x0108048f95180520ULL
#define ZX279132_PPU_PC289_ORIG	0x029064efc0000020ULL
#define ZX279132_PPU_PC806_ORIG		0x029062e7c0036020ULL

static int ppu_sqm_ext_prepare(void __iomem *pps, const u8 *image)
{
	static const u64 sqm_ext_prog[8] = {
		0x050640e680008524ULL, /* 10800: D-07 copy SPR[25][4:0] <- SPR[28][30:26] */
		0x029048e7c0040000ULL, /* 10801: cbr SPR[28][31]==0 -> PC 2336 */
		0x05064aee80000525ULL, /* 10802: copy SPR[25][10:5] <- SPR[29][31:26] */
		0x0000000000000000ULL, /* 10803: NOP (RAW guard) */
		0x050656e7c0000520ULL, /* 10804: copy SPR[25][11] <- SPR[28][31] */
		0x0108151b04908520ULL, /* 10805: branch -> PC 2337 */
		0x0000000000000000ULL, /* 10806: pad */
		0x0000000000000000ULL, /* 10807: pad */
	};
	int ret;

	/* ZWRT gate: PC2334 and PC806 must be the expected ORIG instructions. */
	if (get_unaligned_be64(image + MCODE_HEADER + 2334 * 8) !=
	    ZX279132_PPU_PC2334_ORIG) {
		printf("[D07] skip PC2334 image=%016llx expected=%016llx\n",
		       (unsigned long long)get_unaligned_be64(
			       image + MCODE_HEADER + 2334 * 8),
		       (unsigned long long)ZX279132_PPU_PC2334_ORIG);
		return 0;
	}
	if (get_unaligned_be64(image + MCODE_HEADER + 806 * 8) !=
	    ZX279132_PPU_PC806_ORIG) {
		printf("[D07] skip PC806 image=%016llx expected=%016llx\n",
		       (unsigned long long)get_unaligned_be64(
			       image + MCODE_HEADER + 806 * 8),
		       (unsigned long long)ZX279132_PPU_PC806_ORIG);
		return 0;
	}

	{
		u64 block[4], block288[4], block804[4];

		/* Match ZWRT 406: D-07 SPR bits overlap retired OEM tunnel branches.
		 * Preserve each four-instruction block, including our PC807 trampoline.
		 */
		ret = zx279132_ppu_read_block(pps, 288, block288);
		if (ret)
			return ret;
		if (block288[1] != ZX279132_PPU_PC289_ORIG && block288[1] != 0)
			return -ESTALE;
		ret = zx279132_ppu_read_block(pps, 804, block804);
		if (ret)
			return ret;
		if (block804[2] != ZX279132_PPU_PC806_ORIG && block804[2] != 0)
			return -ESTALE;
		ret = zx279132_ppu_read_block(pps, 2332, block);
		if (ret)
			return ret;
		if (block[2] != ZX279132_PPU_PC2334_ORIG &&
		    block[2] != ZX279132_PPU_PC2334_HOOK)
			return -ESTALE;

		ret = ppu_write_verified(pps, ZX279132_PPU_SQM_D07_PC,
					 sqm_ext_prog);
		if (ret)
			return ret;
		ret = ppu_write_verified(pps, ZX279132_PPU_SQM_D07_PC + 4,
					 sqm_ext_prog + 4);
		if (ret)
			return ret;
		block288[1] = 0;
		ret = ppu_write_verified(pps, 288, block288);
		if (ret)
			return ret;
		block804[2] = 0;
		ret = ppu_write_verified(pps, 804, block804);
		if (ret)
			return ret;
		block[2] = ZX279132_PPU_PC2334_HOOK;
		ret = ppu_write_verified(pps, 2332, block);
		if (ret) {
			printf("[D07] hook write failed ret=%d\n", ret);
			return ret;
		}
		{
			u64 verify0[4], verify1[4], verify2[4];

			ret = zx279132_ppu_read_block(pps,
					ZX279132_PPU_SQM_D07_PC, verify0);
			if (!ret)
				ret = zx279132_ppu_read_block(pps,
					ZX279132_PPU_SQM_D07_PC + 4, verify1);
			if (!ret)
				ret = zx279132_ppu_read_block(pps, 2332, verify2);
			if (ret) {
				printf("[D07] readback failed ret=%d\n", ret);
				return ret;
			}
			printf("[D07] installed pc10800=%016llx pc10804=%016llx pc2334=%016llx\n",
			       (unsigned long long)verify0[0],
			       (unsigned long long)verify1[0],
			       (unsigned long long)verify2[2]);
		}
		return 0;
	}
}

/* Caller owns the verified image and has blocked packet admission. */
int zx279132_ppu_load_native(void __iomem *nppt, void __iomem *pps,
			     const u8 *image, size_t size)
{
	u64 tramp[ZX279132_PPU_SE_TRAMP_MAX][4];
	u8 *img;
	u32 first, pc, gate;
	int tramps, ret;

	if (!image || size != MCODE_SIZE ||
	    get_unaligned_be32(image) != MCODE_MAGIC ||
	    get_unaligned_be32(image + 8) != MCODE_SLOTS ||
	    crc32(0, image, size) != MCODE_CRC32)
		return -EINVAL;
	first = get_unaligned_be32(image + 12);
	if (!first || first > MCODE_TAIL_PC)
		return -EINVAL;
	first = ALIGN(first, 4);
	ret = ppu_walk_tags(NULL, NULL, image, size, false);
	if (ret)
		return ret;

	img = malloc(MCODE_SIZE);
	if (!img)
		return -ENOMEM;
	memcpy(img, image, MCODE_SIZE);
	{
		const char *ms = env_get("xlatemask");
		unsigned int mask = ms ? simple_strtoul(ms, NULL, 0) : 0x3fU;

		printf("[XLATE] mask=%#x\n", mask);
		tramps = zx279132_ppu_translate_mcode(img, first, tramp, mask);
	}
	if (tramps < 0) {
		free(img);
		return tramps;
	}

	gate = readl(pps + PPU_AGCLK);
	if (gate & PPU_CORE_AGCLK)
		writel(gate & ~PPU_CORE_AGCLK, pps + PPU_AGCLK);
	for (pc = 0; pc < first; pc += 4) {
		ret = ppu_write_block(pps, pc, img + MCODE_HEADER + pc * 8);
		if (ret)
			goto restore;
	}
	clrbits_le32(pps + PPU_IKEY_AFULL, GENMASK(4, 0));
	for (pc = MCODE_TAIL_PC; pc < MCODE_SLOTS; pc += 4) {
		/* ZX279132 PPU SRAM is 16K: OEM tail sits at PC 16304..16383. */
		ret = ppu_write_block(pps, pc - MCODE_TAIL_PC +
				      ZX279132_PPU_OEM_TAIL_START,
				      img + MCODE_HEADER + pc * 8);
		if (ret)
			goto restore;
	}
	{
		unsigned int t;

		for (t = 0; t < tramps; t++) {
			ret = ppu_write_verified(pps,
				ZX279132_PPU_SE_TRAMP_PC + SE_TRAMP_SLOTS * t,
				tramp[t]);
			if (ret)
				goto restore;
		}
	}
	ret = ppu_multi_port_patch(pps, img);
	if (ret)
		goto restore;
	ret = ppu_sqm_ext_prepare(pps, img);
	if (ret)
		goto restore;
	ret = ppu_walk_tags(nppt, pps, img, size, true);
restore:
	free(img);
	writel(gate, pps + PPU_AGCLK);
	return ret;
}
