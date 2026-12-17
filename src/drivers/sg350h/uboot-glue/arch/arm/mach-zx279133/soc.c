// SPDX-License-Identifier: GPL-2.0+

#include <asm/armv8/mmu.h>
#include <asm/system.h>
#include <linux/sizes.h>
#include <configs/sg350h-nppt.h>

static struct mm_region zx279133_mem_map[] = {
	{
		.virt = 0,
		.phys = 0,
		.size = SZ_512M,
		.attrs = PTE_BLOCK_MEMTYPE(MT_DEVICE_NGNRNE) |
			 PTE_BLOCK_NON_SHARE | PTE_BLOCK_PXN | PTE_BLOCK_UXN,
	}, {
		.virt = 0x80000000,
		.phys = 0x80000000,
		.size = SG350H_SEDDR_BASE - 0x80000000,
		.attrs = PTE_BLOCK_MEMTYPE(MT_NORMAL) | PTE_BLOCK_INNER_SHARE,
	}, {
		.virt = SG350H_SEDDR_BASE,
		.phys = SG350H_SEDDR_BASE,
		.size = SG350H_SEDDR_SIZE,
		.attrs = PTE_BLOCK_MEMTYPE(MT_NORMAL_NC) |
			 PTE_BLOCK_OUTER_SHARE | PTE_BLOCK_PXN | PTE_BLOCK_UXN,
	}, {
		.virt = SG350H_SEDDR_BASE + SG350H_SEDDR_SIZE,
		.phys = SG350H_SEDDR_BASE + SG350H_SEDDR_SIZE,
		.size = SG350H_BMU_BASE - (SG350H_SEDDR_BASE + SG350H_SEDDR_SIZE),
		.attrs = PTE_BLOCK_MEMTYPE(MT_NORMAL) | PTE_BLOCK_INNER_SHARE,
	}, {
		.virt = SG350H_BMU_BASE,
		.phys = SG350H_BMU_BASE,
		.size = SG350H_DMA_END - SG350H_BMU_BASE,
		.attrs = PTE_BLOCK_MEMTYPE(MT_NORMAL_NC) |
			 PTE_BLOCK_OUTER_SHARE | PTE_BLOCK_PXN | PTE_BLOCK_UXN,
	}, {
		.virt = SG350H_DMA_END,
		.phys = SG350H_DMA_END,
		.size = 0xa0000000 - SG350H_DMA_END,
		.attrs = PTE_BLOCK_MEMTYPE(MT_NORMAL) | PTE_BLOCK_INNER_SHARE,
	}, {
		0,
	},
};

struct mm_region *mem_map = zx279133_mem_map;
