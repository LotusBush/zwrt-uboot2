// SPDX-License-Identifier: GPL-2.0+

#include <asm/armv8/mmu.h>
#include <asm/system.h>
#include <linux/sizes.h>
#include <configs/g7615-nppt.h>

#define ZX_REG_DEV_ATTR	(PTE_BLOCK_MEMTYPE(MT_DEVICE_NGNRNE) | \
			 PTE_BLOCK_NON_SHARE | PTE_BLOCK_PXN | PTE_BLOCK_UXN)
#define ZX_REG_NORM_ATTR	(PTE_BLOCK_MEMTYPE(MT_NORMAL) | PTE_BLOCK_INNER_SHARE)
#define ZX_REG_NC_ATTR	(PTE_BLOCK_MEMTYPE(MT_NORMAL_NC) | \
			 PTE_BLOCK_OUTER_SHARE | PTE_BLOCK_PXN | PTE_BLOCK_UXN)

static struct mm_region zx279132_mem_map[] = {
	{
		.virt = 0, .phys = 0, .size = SZ_512M,
		.attrs = ZX_REG_DEV_ATTR,
	}, {
		.virt = 0x80000000, .phys = 0x80000000,
		.size = G7615_IPSEC_BASE - 0x80000000,
		.attrs = ZX_REG_NORM_ATTR,
	}, {
		.virt = G7615_IPSEC_BASE, .phys = G7615_IPSEC_BASE,
		.size = G7615_IPSEC_SIZE,
		.attrs = ZX_REG_NC_ATTR,
	}, {
		.virt = G7615_IPSEC_BASE + G7615_IPSEC_SIZE,
		.phys = G7615_IPSEC_BASE + G7615_IPSEC_SIZE,
		.size = G7615_SEDDR_BASE - (G7615_IPSEC_BASE + G7615_IPSEC_SIZE),
		.attrs = ZX_REG_NORM_ATTR,
	}, {
		.virt = G7615_SEDDR_BASE, .phys = G7615_SEDDR_BASE,
		.size = G7615_SEDDR_SIZE,
		.attrs = ZX_REG_NC_ATTR,
	}, {
		.virt = G7615_WOE_BASE, .phys = G7615_WOE_BASE,
		.size = G7615_WOE_SIZE,
		.attrs = ZX_REG_NC_ATTR,
	}, {
		.virt = G7615_BMU_BASE, .phys = G7615_BMU_BASE,
		.size = G7615_DMA_END - G7615_BMU_BASE,
		.attrs = ZX_REG_NC_ATTR,
	}, {
		.virt = G7615_DMA_END, .phys = G7615_DMA_END,
		.size = G7615_SECMON_BASE - G7615_DMA_END,
		.attrs = ZX_REG_NORM_ATTR,
	}, {
		.virt = G7615_SECMON_BASE, .phys = G7615_SECMON_BASE,
		.size = G7615_SECMON_SIZE,
		.attrs = ZX_REG_NC_ATTR,
	}, {
		.virt = 0, .phys = 0, .size = 0,
		.attrs = 0,
	},
};

struct mm_region *mem_map = zx279132_mem_map;
