// SPDX-License-Identifier: GPL-2.0+

#include <fdtdec.h>
#include <fdt_support.h>
#include <asm/global_data.h>
#include <linux/sizes.h>
#include <asm/system.h>

DECLARE_GLOBAL_DATA_PTR;

/* Saved in start.S from the previous stage's VBAR_EL3 (OEM PSCI monitor). */
u64 zx_saved_vbar_el3 = ~0ULL;
/* non-zero initialisers keep these in .data (zero-init .bss landed on
 * __rel_dyn_start and corrupted the relocation table) */
u32 zx_saved_vbar0 = 0xdeadbeef;
u32 zx_saved_vbar400 = 0xdeadbeef;

/*
 * The OEM boot flow keeps the EL3 Secure Monitor / PSCI resident blob at
 * 0x9ff70000, inside the top 19 MiB of DDR that Linux reserves as
 * bmu-reserved-memory (0x9ed00000..0x9fffffff).  U-Boot's default relocation
 * target is the top of DRAM, so it overwrites that blob and the kernel takes
 * an undefined-instruction fault on its first SMC.  Keep U-Boot below the
 * reserved tail of DRAM.
 */
#define G7615_USABLE_RAM_TOP	0x9d000000UL

phys_addr_t board_get_usable_ram_top(phys_size_t total_size)
{
	return min(gd->ram_top, (phys_addr_t)G7615_USABLE_RAM_TOP);
}
#ifdef CONFIG_RTK_WEB_FAILSAFE
#include "failsafe/failsafe.h"
#include "boot_menu.h"
extern void zx_pio_probe_early(void);
extern void zx_reg_capture_early(void);
#endif


/*
 * Keep the kernel off the memory U-Boot (and its EL3 PSCI code/vectors)
 * occupies after relocation.  Without this the kernel's top-down memblock
 * allocations reuse that region and the first SMC (e.g. PSCI CPU_SUSPEND
 * from cpuidle) jumps into overwritten memory.
 */
int ft_board_setup(void *blob, struct bd_info *bd)
{
	u64 base = (u64)gd->relocaddr;
	u64 size = (u64)gd->mon_len;
	int parent, node, ret;
	fdt64_t rsv[2];

	size = (size + 0xfffULL) & ~0xfffULL;
	{
		int cpus = fdt_path_offset(blob, "/cpus");
		int cpu1 = (cpus >= 0) ? fdt_subnode_offset(blob, cpus, "cpu@1") : -1;

		if (cpu1 >= 0) {
			int dr = fdt_del_node(blob, cpu1);
			printf("  [FDT] delete cpu@1 -> %d\n", dr);
		} else {
			printf("  [FDT] cpu@1 not found (%d)\n", cpu1);
		}
	}
	parent = fdt_path_offset(blob, "/reserved-memory");
	if (parent < 0) {
		printf("  [FDT] no /reserved-memory node (%d)\n", parent);
		return 0;
	}
	node = fdt_add_subnode(blob, parent, "u-boot");
	if (node < 0) {
		printf("  [FDT] add u-boot reserved node failed (%d)\n", node);
		return 0;
	}
	rsv[0] = cpu_to_fdt64(base);
	rsv[1] = cpu_to_fdt64(size);
	ret = fdt_setprop(blob, node, "reg", rsv, sizeof(rsv));
	if (!ret)
		ret = fdt_setprop(blob, node, "no-map", NULL, 0);
	if (ret) {
		printf("  [FDT] set u-boot reserved props failed (%d)\n", ret);
		return 0;
	}
	printf("  [FDT] reserved-memory u-boot: 0x%llx..0x%llx\n",
	       (unsigned long long)base, (unsigned long long)(base + size));
	return 0;
}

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
	printf("  [BOOT] running at EL%u\n", current_el());
#ifdef CONFIG_RTK_WEB_FAILSAFE
	zx_boot_menu();
#endif
	return 0;
}

#if CONFIG_IS_ENABLED(ZX279132_GE)
#include <asm/io.h>
#include <configs/g7615-nppt.h>
#include <linux/errno.h>
#include <lmb.h>
#include <mapmem.h>
#include <u-boot/crc.h>
#include "../../../drivers/net/zx279132/zx279132.h"

extern const u8 g7615_ppu_start[], g7615_ppu_end[];

static void g7615_dma_publish(void *cpu, size_t size)
{
	/* The board MMU maps these windows as Normal Non-cacheable. */
	wmb();
}

static struct zx279132_dma_window g7615_dma_window(phys_addr_t base,
						   size_t size)
{
	return (struct zx279132_dma_window) {
		.cpu = map_sysmem(base, size),
		.phys = base,
		.size = size,
		.publish = g7615_dma_publish,
	};
}

/* DT reservations may coalesce into a single LMB interval. */
static bool g7615_dma_reserved(phys_addr_t base, phys_size_t size)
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

int zx279132_ge_board_resources(struct zx279132_nppt_config *cfg,
				struct zx279132_idm_ring *ring)
{
	size_t image_size = (uintptr_t)g7615_ppu_end - (uintptr_t)g7615_ppu_start;

	if (!image_size)
		return -ENOENT;
	if (image_size != 103456 || crc32(0, g7615_ppu_start, image_size) != 0xef1d7647)
		return -EINVAL;

	if (!g7615_dma_reserved(G7615_BMU_BASE, G7615_BMU_SIZE) ||
	    !g7615_dma_reserved(G7615_HASH_BASE, G7615_HASH_SIZE) ||
	    !g7615_dma_reserved(G7615_IDM_BASE, G7615_IDM_SIZE) ||
	    !g7615_dma_reserved(G7615_SEDDR_BASE, G7615_SEDDR_SIZE)) {
		puts("G7615: NPPT DMA windows lack LMB reservations\n");
		return -EPERM;
	}

	cfg->bmu = g7615_dma_window(G7615_BMU_BASE, G7615_BMU_SIZE);
	cfg->hash = g7615_dma_window(G7615_HASH_BASE, G7615_HASH_SIZE);
	cfg->seddr = g7615_dma_window(G7615_SEDDR_BASE, G7615_SEDDR_SIZE);
	cfg->mcode = g7615_ppu_start;
	cfg->mcode_size = image_size;
	/* ZWRT uses ARM64 direct DMA with no NPPT bus translation. */
	ring->cpu = map_sysmem(G7615_IDM_BASE, G7615_IDM_SIZE);
	ring->dma = G7615_IDM_BASE;
	ring->size = G7615_IDM_SIZE;
	return 0;
}
#endif
