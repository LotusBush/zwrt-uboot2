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
#define SG350H_USABLE_RAM_TOP	0x9d000000UL

phys_addr_t board_get_usable_ram_top(phys_size_t total_size)
{
	return min(gd->ram_top, (phys_addr_t)SG350H_USABLE_RAM_TOP);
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
	zx_reg_capture_early();
	printf("  [DIAG] 20:28 build: in-driver MAPTEST A/B/C + board_late_init call #1, NO_DMA forced\n");
#endif
	return 0;
}

int board_late_init(void)
{
	printf("  [BOOT] running at EL%u\n", current_el());
#ifdef CONFIG_RTK_WEB_FAILSAFE
	extern void zx_pio_probe(void);
	printf("  [PIOPROBE] === call #1: after NAND probe/scan, before FIT read ===\n");
	zx_pio_probe();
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
