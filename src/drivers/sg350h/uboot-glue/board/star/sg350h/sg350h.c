// SPDX-License-Identifier: GPL-2.0+

#include <fdtdec.h>
#ifdef CONFIG_RTK_WEB_FAILSAFE
#include "failsafe/failsafe.h"
#include "boot_menu.h"
#endif

int dram_init(void)
{
	/* The RAM image is entered after the preceding stage trains DDR. */
	return fdtdec_setup_mem_size_base();
}

int dram_init_banksize(void)
{
	return fdtdec_setup_memory_banksize();
}

int board_init(void)
{
#ifdef CONFIG_RTK_WEB_FAILSAFE
	rtk_board_reset_latch();
#endif
	return 0;
}

int board_late_init(void)
{
#ifdef CONFIG_RTK_WEB_FAILSAFE
	zx_boot_menu();
#endif
	return 0;
}

#if CONFIG_IS_ENABLED(ZX279133_GE)
#include <asm/io.h>
#include <configs/sg350h-nppt.h>
#include <linux/errno.h>
#include <lmb.h>
#include <mapmem.h>
#include <u-boot/crc.h>
#include "../../../drivers/net/zx279133/zx279133.h"

extern const u8 sg350h_ppu_start[], sg350h_ppu_end[];

static void sg350h_dma_publish(void *cpu, size_t size)
{
	/* The board MMU maps these windows as Normal Non-cacheable. */
	wmb();
}

static struct zx279133_dma_window sg350h_dma_window(phys_addr_t base,
						    size_t size)
{
	return (struct zx279133_dma_window) {
		.cpu = map_sysmem(base, size),
		.phys = base,
		.size = size,
		.publish = sg350h_dma_publish,
	};
}

/* DT reservations may coalesce into a single LMB interval. */
static bool sg350h_dma_reserved(phys_addr_t base, phys_size_t size)
{
	const struct alist *used = &lmb_get()->used_mem;
	const struct lmb_region *region;

	alist_for_each(region, used) {
		phys_size_t offset;

		if (!(region->flags & LMB_NOMAP) || base < region->base)
			continue;
		offset = base - region->base;
		if (offset < region->size && size <= region->size - offset)
			return true;
	}
	return false;
}

int zx279133_ge_board_resources(struct zx279133_nppt_config *cfg,
				struct zx279133_idm_ring *ring)
{
	size_t image_size = (uintptr_t)sg350h_ppu_end - (uintptr_t)sg350h_ppu_start;

	if (!image_size)
		return -ENOENT;
	if (image_size != 103456 || crc32(0, sg350h_ppu_start, image_size) != 0xef1d7647)
		return -EINVAL;

	if (!sg350h_dma_reserved(SG350H_BMU_BASE, SG350H_BMU_SIZE) ||
	    !sg350h_dma_reserved(SG350H_HASH_BASE, SG350H_HASH_SIZE) ||
	    !sg350h_dma_reserved(SG350H_IDM_BASE, SG350H_IDM_SIZE) ||
	    !sg350h_dma_reserved(SG350H_SEDDR_BASE, SG350H_SEDDR_SIZE)) {
		puts("SG350H: NPPT DMA windows lack LMB reservations\n");
		return -EPERM;
	}

	cfg->bmu = sg350h_dma_window(SG350H_BMU_BASE, SG350H_BMU_SIZE);
	cfg->hash = sg350h_dma_window(SG350H_HASH_BASE, SG350H_HASH_SIZE);
	cfg->seddr = sg350h_dma_window(SG350H_SEDDR_BASE, SG350H_SEDDR_SIZE);
	cfg->mcode = sg350h_ppu_start;
	cfg->mcode_size = image_size;
	/* ZWRT uses ARM64 direct DMA with no NPPT bus translation. */
	ring->cpu = map_sysmem(SG350H_IDM_BASE, SG350H_IDM_SIZE);
	ring->dma = SG350H_IDM_BASE;
	ring->size = SG350H_IDM_SIZE;
	return 0;
}
#endif
