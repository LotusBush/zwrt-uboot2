// SPDX-License-Identifier: GPL-2.0+
/*
 * Native ZX279132 NP/PPU bring-up ported from immortalwrt-wen
 * target/linux/zx279132/files-6.18/drivers/net/ethernet/zte/zx279132_eth.c
 *
 * Replaces the ZWRT ZX279133 mcode_intel.bin path. The ZX279132 PPU is a
 * 62-instruction direct-forward program: CPU TX frames go to the descriptor
 * outport with no L2/FDB lookup, so broadcast ARP egress works.
 */

#include <asm/io.h>
#include <linux/delay.h>
#include <linux/errno.h>
#include <linux/iopoll.h>
#include <stdio.h>
#include "zx279132.h"
#include "ppu_native.h"

#define PPU_INS_LO		0x090d0cUL
#define PPU_GRP_TRIG		0x090d00UL
#define PPU_GRP_RDY		0x090d04UL
#define PPU_IKEY_AFULL		0x09043cUL

#define SPA_CTRL		0x08054UL
#define SPA_STAT		0x08058UL
#define SPA_DATA		0x0805cUL

#define RST_CTRL		0x2c0004UL
#define GREG_INIT_STAT		0x0080UL

#define IDM_BASE		0x280000UL
#define IDM_INT_MASK		0x040UL

static int spa_wait(void __iomem *nppt)
{
	u32 stat;
	return readl_poll_sleep_timeout(nppt + SPA_STAT, stat, stat & 1U,
					1, 5000);
}

static int spa_write_attr_entry(void __iomem *nppt, u32 entry)
{
	u32 port = entry >> 21;
	u32 bit0 = (entry >> 20) & 1U;
	u32 mode4 = (entry >> 16) & 0xfU;
	u32 pc = entry & 0xffffU;
	u32 val;
	int ret;

	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel((port << 20) | 0x08000000U, nppt + SPA_CTRL);
	ret = spa_wait(nppt);
	if (ret)
		return ret;
	val = (readl(nppt + SPA_DATA) & 0xff000000U) |
	      bit0 | (pc << 1) | (mode4 << 15);
	if (port == 15U)
		val &= ~BIT(31);
	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel(port << 20, nppt + SPA_CTRL);
	writel(val, nppt + SPA_DATA);
	return spa_wait(nppt);
}

static int spa_set_pkt_filter(void __iomem *nppt, u32 port)
{
	u32 val;
	int ret;

	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel((port << 20) | 0x0800000aU, nppt + SPA_CTRL);
	ret = spa_wait(nppt);
	if (ret)
		return ret;
	val = (readl(nppt + SPA_DATA) & 0xf0000000U) | 0x0fffc00cU;
	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel((port << 20) | 0x0aU, nppt + SPA_CTRL);
	writel(val, nppt + SPA_DATA);
	return 0;
}

static int spa_set_port_cfg1(void __iomem *nppt, u32 port)
{
	u32 val;
	int ret;

	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel((port << 20) | 0x08000001U, nppt + SPA_CTRL);
	ret = spa_wait(nppt);
	if (ret)
		return ret;
	val = (readl(nppt + SPA_DATA) & ~0x00000fffU) | 0x0000088fU;
	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel((port << 20) | 0x01U, nppt + SPA_CTRL);
	writel(val, nppt + SPA_DATA);
	return 0;
}

static int spa_write_pkt_type(void __iomem *nppt, u32 idx, u32 val)
{
	int ret;

	ret = spa_wait(nppt);
	if (ret)
		return ret;
	writel(0x04000000U | (idx & 0x1ffU), nppt + SPA_CTRL);
	writel(val, nppt + SPA_DATA);
	return spa_wait(nppt);
}

/* Load the 62-instruction direct-forward PPU program into every group. */
static int ppu_load_program(void __iomem *pps)
{
	static const u32 nop_lo = 0x00000040U;
	static const u32 nop_hi = 0x00180000U;
	u32 grp, slot, stat;
	int ret;

	clrbits_le32(pps + PPU_IKEY_AFULL, 0x6U);
	for (grp = 0; grp < 4096U; grp++) {
		ret = readl_poll_sleep_timeout(pps + PPU_GRP_RDY, stat,
					       stat & 1U, 1, 5000);
		if (ret)
			return ret;
		for (slot = 0; slot < 4; slot++) {
			u32 idx = grp * 4U + slot;
			u32 lo = idx < ARRAY_SIZE(ppu_native_insns) ?
				 ppu_native_insns[idx].lo : nop_lo;
			u32 hi = idx < ARRAY_SIZE(ppu_native_insns) ?
				 ppu_native_insns[idx].hi : nop_hi;

			writel(lo, pps + PPU_INS_LO + slot * 8U);
			writel(hi, pps + PPU_INS_LO + slot * 8U + 4U);
		}
		writel(grp, pps + PPU_GRP_TRIG);
		ret = readl_poll_sleep_timeout(pps + PPU_GRP_TRIG, stat,
					       stat & 1U, 1, 5000);
		if (ret)
			return ret;
	}
	return 0;
}

/* Native NP/PPU/SPA bring-up. Caller enabled clocks and stopped MACs. */
int zx279132_native_ppu_init(void __iomem *nppt, void __iomem *pps)
{
	static const u32 port_attrs[9] = {
		0x0010002cU,
		0x0031002cU, 0x0052002cU, 0x0073002cU, 0x0094002cU,
		0x00b5002cU, 0x00d6002cU, 0x00f7002cU,
		0x01f80000U,
	};
	static const u32 filter_ports[9] = { 0, 1, 2, 3, 4, 5, 6, 7, 15 };
	static const u32 pon_pkt_types[4] = { 0x100U, 0x180U, 0x101U, 0x181U };
	static const u32 cpu_pkt_types[4] = { 0x000U, 0x080U, 0x001U, 0x081U };
	unsigned int i;
	int ret;

	printf("G7615: native ZX279132 PPU (62-inst direct-forward)\n");
	ret = ppu_load_program(pps);
	if (ret)
		return ret;
	for (i = 0; i < ARRAY_SIZE(port_attrs); i++) {
		ret = spa_write_attr_entry(nppt, port_attrs[i]);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(pon_pkt_types); i++) {
		ret = spa_write_pkt_type(nppt, pon_pkt_types[i], 0x00f2802cU);
		if (ret)
			return ret;
	}
	for (i = 0; i < ARRAY_SIZE(cpu_pkt_types); i++) {
		ret = spa_write_pkt_type(nppt, cpu_pkt_types[i], 0x00f28000U);
		if (ret)
			return ret;
	}
	for (i = 0; i < 64; i++) {
		u32 stat;
		ret = readl_poll_sleep_timeout(pps + 0x0800d0, stat,
					       stat & 1U, 1, 5000);
		if (ret)
			return ret;
		writel(0, pps + 0x0800d8);
		writel(i, pps + 0x0800d4);
	}
	{
		u32 stat;
		ret = readl_poll_sleep_timeout(pps + 0x0800d0, stat,
					       stat & 1U, 1, 5000);
		if (ret)
			return ret;
	}
	writel(0x0fa0000cU, nppt + 0x2040);
	writel(0x3e80000cU, nppt + 0x2044);
	for (i = 0; i < 4; i++)
		writel(0x81008100U, nppt + 0x8284 + i * 4U);
	for (i = 0; i < ARRAY_SIZE(filter_ports); i++) {
		ret = spa_set_port_cfg1(nppt, filter_ports[i]);
		if (ret)
			return ret;
		ret = spa_set_pkt_filter(nppt, filter_ports[i]);
		if (ret)
			return ret;
	}
	writel(0x00000009U, nppt + 0xc008);
	writel(0x00003e00U, nppt + 0xc000);
	writel(0x00003fffU, nppt + 0xc004);
	writel(0x3d003d00U, nppt + 0xc05c);
	return 0;
}

/* Minimal native NP core reset/init before the PPU program. */
int zx279132_native_np_init(void __iomem *nppt, void __iomem *pps)
{
	u32 v;
	int ret;

	writel(2U, nppt + 0x04000);
	writel(0xffffffffU, nppt + IDM_BASE + IDM_INT_MASK);

	v = readl(pps + 0x000c);
	if ((v & 0x7abffU) != 0x7abffU) {
		writel(v | 0x7abffU, pps + 0x000c);
		mdelay(2);
	}
	ret = readl_poll_sleep_timeout(pps + 0x040008, v,
				       (v & 0x1fU) == 0x1fU, 25, 20000);
	if (ret)
		return ret;
	ret = readl_poll_sleep_timeout(pps + 0x048084, v,
				       (v & 1U) == 1U, 25, 20000);
	if (ret)
		return ret;

	writel(0xffffffffU, nppt + RST_CTRL);
	udelay(100);
	ret = readl_poll_sleep_timeout(nppt + GREG_INIT_STAT, v,
				       (v & 0x1fdU) == 0x1fdU, 25, 20000);
	if (ret)
		return ret;

	clrbits_le32(nppt + 0x2c0014, 0x01ffffffU);
	clrbits_le32(nppt + 0x2c0018, 0x0fffffffU);
	writel(0x00001042U, nppt + 0x04010);
	writel(0x28000800U, nppt + 0x0068);
	writel(0x000005eeU, nppt + 0x006c);
	writel(0x000005eeU, nppt + 0x20078);

	writel(0x7U, nppt + 0x10004);
	readl_poll_sleep_timeout(nppt + 0x10004, v, !(v & 0x7U), 1, 5000);
	writel(0x0aU, nppt + 0x10000);
	writel(0x01010202U, nppt + 0x10040);
	clrbits_le32(nppt + 0x14000, BIT(0));

	for (v = 0; v < 4U; v++)
		clrbits_le32(nppt + 0x0034U + v * 4U, 0x40000U);
	clrbits_le32(nppt + 0x004cU, 0x10000U);
	clrbits_le32(nppt + 0x00d0U, 0x410U);
	clrbits_le32(nppt + 0x00d4U, 0x410U);

	writel(0, nppt + 0x3c000);
	writel(0x5000U, nppt + 0x24060);
	writel(0x4bb84fa0U, nppt + 0x24014);
	writel(0, nppt + 0x24018);
	writel(0xfU, nppt + 0x24000);
	ret = readl_poll_sleep_timeout(nppt + 0x24004, v,
				       (v & 0xfU) == 0xfU, 10, 10000);
	if (ret)
		return ret;
	return 0;
}
