/* SPDX-License-Identifier: GPL-2.0 */
/* Minimal FIT/FDT reader + gzip kernel loader + jump. Self-contained. */
#include <stdint.h>
#include <stddef.h>
#include "hw.h"
#include "fit.h"
#include "board.h"

#define FDT_MAGIC 0xd00dfeedU
#define FDT_BEGIN_NODE 1
#define FDT_END_NODE   2
#define FDT_PROP       3
#define FDT_NOP        4
#define FDT_END        9

static uint32_t be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

struct fdt { const uint8_t *base; uint32_t off_dt, off_str; };

/* Skip a node's name (NUL-terminated, padded to 4). Returns next token ptr. */
static const uint8_t *skip_name(const uint8_t *p)
{	p += 4; while (*p) p++; return (const uint8_t *)(((uintptr_t)p + 3) & ~3UL); }

/* Return property value+len for `name` among the DIRECT properties of the
 * node beginning at `node` (a BEGIN_NODE token). Does not descend. */
static const uint8_t *node_prop(struct fdt *f, const uint8_t *node,
                                const char *name, uint32_t *len)
{
	const uint8_t *p = node + 4;
	while (*p) p++;
	p = (const uint8_t *)(((uintptr_t)p + 3) & ~3UL); /* after BEGIN_NODE name */
	for (;;) {
		uint32_t t = be32(p);
		if (t == FDT_END || t == FDT_END_NODE) break;
		if (t == FDT_PROP) {
			uint32_t ln = be32(p + 4), no = be32(p + 8);
			const uint8_t *val = p + 12;
			const char *pn = (const char *)f->base + f->off_str + no;
			if (bw_strcmp(pn, name) == 0) { *len = ln; return val; }
			p = val + ((ln + 3) & ~3U);
		} else if (t == FDT_BEGIN_NODE) {
			p = skip_name(p); /* skip child subtree is complex; depth track */
			int d = 1;
			while (d > 0) {
				uint32_t u = be32(p);
				if (u == FDT_BEGIN_NODE) { d++; p = skip_name(p); }
				else if (u == FDT_END_NODE) { d--; p += 4; }
				else if (u == FDT_PROP) {
					uint32_t ln = be32(p + 4);
					p += 12 + ((ln + 3) & ~3U);
				} else p += 4;
			}
		} else p += 4;
	}
	return NULL;
}

/* Find a direct child node named `name` under `parent` (BEGIN_NODE token). */
static const uint8_t *node_child(struct fdt *f, const uint8_t *parent,
                                 const char *name)
{
	const uint8_t *p = parent + 4;
	while (*p) p++;
	p = (const uint8_t *)(((uintptr_t)p + 3) & ~3UL);
	for (;;) {
		uint32_t t = be32(p);
		if (t == FDT_END || t == FDT_END_NODE) return NULL;
		if (t == FDT_BEGIN_NODE) {
			const char *nm = (const char *)p + 4;
			if (bw_strcmp(nm, name) == 0) return p;
			p = skip_name(p);
			int d = 1;
			while (d > 0) {
				uint32_t u = be32(p);
				if (u == FDT_BEGIN_NODE) { d++; p = skip_name(p); }
				else if (u == FDT_END_NODE) { d--; p += 4; }
				else if (u == FDT_PROP) { uint32_t ln = be32(p+4); p += 12 + ((ln+3)&~3U); }
				else p += 4;
			}
		} else if (t == FDT_PROP) {
			uint32_t ln = be32(p + 4);
			p += 12 + ((ln + 3) & ~3U);
		} else p += 4;
	}
	return NULL;
}

/* Find a node by full path from root (e.g. "/configurations"). */
static const uint8_t *fdt_path(struct fdt *f, const char *path)
{
	const uint8_t *p = f->base + f->off_dt;
	/* root */
	const uint8_t *cur = p;
	if (!path || !*path || !bw_strcmp(path, "/")) return cur;
	/* split path by '/' and descend */
	const char *s = path;
	while (*s == '/') s++;
	char comp[64];
	for (;;) {
		const char *e = s;
		while (*e && *e != '/') e++;
		uint32_t n = (uint32_t)(e - s);
		if (n > 63) return NULL;
		bw_memcpy(comp, s, n); comp[n] = 0;
		cur = node_child(f, cur, comp);
		if (!cur) return NULL;
		s = e;
		while (*s == '/') s++;
		if (!*s) break;
	}
	return cur;
}

/* Read a FIT load/entry address (4-byte or 8-byte cell). */
static uintptr_t fdt_addr(const uint8_t *v, uint32_t ln, uintptr_t def)
{
	if (!v) return def;
	if (ln == 8) {
		uint32_t hi = be32(v), lo = be32(v + 4);
		if (hi) return 0; /* >4 GiB not supported */
		return lo;
	}
	if (ln == 4) return be32(v);
	return def;
}

/* --- early kernel boot markers -----------------------------------------
 * Patch selected "bl target" sites of the freshly inflated kernel so each
 * one prints a letter to the UART (0x10d0d000) before tail-calling the
 * original target.  Stubs live in the zero padding gap between .text end
 * (0x80b25000) and .rodata start (0x80b30000), which is inside the kernel
 * idmap so they stay executable after the MMU is turned on.
 */
struct probe_site {
	uint32_t site_off;   /* physical offset from load of the bl insn */
	uint32_t target_off; /* physical offset from load of bl target */
	char tag;
};

static const struct probe_site probe_sites[] = {
	{ 0xE310A0u, 0xE47974u, 'A' }, /* primary_entry: bl record_mmu_state */
	{ 0xE310A4u, 0xE479C0u, 'B' }, /* bl preserve_boot_args */
	{ 0xE310BCu, 0xE4589Cu, 'C' }, /* bl __pi_create_init_idmap */
	{ 0xE310FCu, 0xE3110Cu, 'D' }, /* bl init_kernel_el */
	{ 0xE31104u, 0xE318D8u, 'E' }, /* bl __cpu_setup */
	{ 0xE315FCu, 0xE31580u, 'F' }, /* __primary_switch: bl __enable_mmu */
	{ 0xE31614u, 0xE45394u, 'G' }, /* bl __pi_early_map_kernel */
	{ 0xE47A64u, 0x03ABFCu, 'H' }, /* __primary_switched: bl set_cpu_boot_mode_flag */
	{ 0xE47A74u, 0xE40748u, 'I' }, /* bl start_kernel */
	{ 0xE4076Cu, 0x051A2Cu, 'J' }, /* start_kernel: bl set_task_stack_end_magic */
	{ 0xE40770u, 0xE4333Cu, 'K' }, /* bl smp_setup_processor_id */
	{ 0xE40774u, 0xE51560u, 'L' }, /* bl cgroup_init_early */
	{ 0xE40790u, 0xE498BCu, 'M' }, /* bl boot_cpu_init */
	{ 0xE407A4u, 0x0159C0u, 'N' }, /* bl _printk (Linux version banner) */
	{ 0xE407ACu, 0xE43370u, 'O' }, /* bl setup_arch */
	{ 0xE433BCu, 0x25C5E0u, 'P' }, /* setup_arch: bl setup_initial_init_mm */
	{ 0xE433D0u, 0xE48A80u, 'Q' }, /* bl early_fixmap_init */
	{ 0xE43404u, 0xE48BA4u, 'R' }, /* bl fixmap_remap_fdt */
	{ 0xE4342Cu, 0xE79AA0u, 'S' }, /* bl early_init_dt_scan */
	{ 0xE43448u, 0x0159C0u, 'T' }, /* bl _printk */
	{ 0xE434A8u, 0xE4069Cu, 'U' }, /* bl parse_early_param */
	{ 0xE4359Cu, 0xE47B3Cu, 'V' }, /* bl arm64_memblock_init */
	{ 0xE435A4u, 0xE486FCu, 'W' }, /* bl paging_init */
};

#define PROBE_STUB_OFF 0xB26000UL /* .text end pad gap, inside kernel idmap */

static void probe_install(uintptr_t load)
{
	uintptr_t stub = load + PROBE_STUB_OFF;
	unsigned i, n = sizeof(probe_sites) / sizeof(probe_sites[0]);

	for (i = 0; i < n; i++) {
		uintptr_t site = load + probe_sites[i].site_off;
		uintptr_t target = load + probe_sites[i].target_off;
		uintptr_t code = stub + (uintptr_t)i * 64;
		volatile uint32_t *p = (volatile uint32_t *)code;
		int64_t dbl = (int64_t)(code - site) >> 2;
		int64_t db  = (int64_t)(target - (code + 48)) >> 2;

		*(volatile uint32_t *)site = 0x94000000u | ((uint32_t)dbl & 0x03FFFFFFu);
		/* Save x0-x3, x9/x10, x16/x17; x0=0x83000002, w1=tag; smc #0;
		 * restore; tail-branch to the original bl target.  EL3 stub
		 * prints the char, so it also works with the EL1 MMU on. */
		p[0] = 0xA9BF07E0u; /* stp x0,x1,[sp,#-16]! */
		p[1] = 0xA9BF0FE2u; /* stp x2,x3,[sp,#-16]! */
		p[2] = 0xA9BF2BE9u; /* stp x9,x10,[sp,#-16]! */
		p[3] = 0xA9BF47F0u; /* stp x16,x17,[sp,#-16]! */
		p[4] = 0xD2800040u; /* movz x0,#2 */
		p[5] = 0xF2B06000u; /* movk x0,#0x8300,lsl#16 */
		p[6] = 0x52800001u | ((uint32_t)probe_sites[i].tag << 5);
		p[7] = 0xD4000003u; /* smc #0 */
		p[8] = 0xA8C147F0u; /* ldp x16,x17,[sp],#16 */
		p[9] = 0xA8C12BE9u; /* ldp x9,x10,[sp],#16 */
		p[10] = 0xA8C10FE2u; /* ldp x2,x3,[sp],#16 */
		p[11] = 0xA8C107E0u; /* ldp x0,x1,[sp],#16 */
		p[12] = 0x14000000u | ((uint32_t)db & 0x03FFFFFFu);
	}
	for (i = 0; i < n; i++)
		dcache_clean_range((void *)(load + probe_sites[i].site_off), 4);
	dcache_clean_range((void *)stub, n * 64);
}

static void jump_kernel(uintptr_t entry, uintptr_t load, uintptr_t fdt)
{
	extern void boot_kernel_el1(uintptr_t fdt, uintptr_t entry);
	extern void el3_exception_vectors(void);
	uint64_t el, scr, vbar;
	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	__asm__ volatile("mrs %0, SCR_EL3" : "=r"(scr));
	__asm__ volatile("mrs %0, VBAR_EL3" : "=r"(vbar));
	bprintf("[BOOT] CurrentEL=EL%llu SCR_EL3=0x%llx VBAR_EL3=0x%llx\n",
	        (unsigned long long)((el >> 2) & 3U),
	        (unsigned long long)scr, (unsigned long long)vbar);
	probe_install(load);
	dcache_clean_range((void *)FIT_BUF_ADDR, FIT_MAX_SIZE);
	dcache_clean_range((void *)load, KERNEL_MAX_SIZE);
	dcache_clean_range((void *)fdt, 0x20000);
	if (((el >> 2) & 3U) == 3U) {
		/* Install our complete PSCI vectors at EL3 and drop to EL1
		 * (same scheme as SG350H U-Boot: EL3 stays resident, kernel
		 * runs at EL1 and SMCs to EL3). */
		__asm__ volatile("msr vbar_el3, %0" : : "r"(el3_exception_vectors) : "memory");
		boot_kernel_el1(fdt, entry);
	} else {
		__asm__ volatile("ic	iallu\n\tdsb\tsy\n\tisb\n\t"
		                 "mov x0, %0\n\tbr %1\n\t"
		                 : : "r"(fdt), "r"(entry) : "memory");
	}
}

static int fit_boot_from_mem(uint8_t *fit)
{
	struct fdt f;
	uint32_t ln, total;
	const uint8_t *v, *cfg, *conf_node, *images, *img;
	char confname[64], kname[64], fname[64];
	unsigned long klen, dlen;

	if (be32(fit) != FDT_MAGIC) {
		bprintf("[BOOT] no FIT magic: %08x\n", be32(fit));
		return -1;
	}
	total = be32(fit + 4);
	if (total < 64 || total > FIT_MAX_SIZE) {
		bprintf("[BOOT] bad FIT size %u\n", total);
		return -1;
	}
	f.base = fit; f.off_dt = be32(fit + 8); f.off_str = be32(fit + 12);
	bprintf("[BOOT] FIT %u bytes, dt@%u str@%u\n", total, f.off_dt, f.off_str);

	/* default config name */
	cfg = fdt_path(&f, "/configurations");
	if (!cfg) { bprintf("[BOOT] no configurations\n"); return -1; }
	v = node_prop(&f, cfg, "default", &ln);
	if (!v) { bprintf("[BOOT] no default\n"); return -1; }
	bw_memcpy(confname, v, ln < 63 ? ln : 63); confname[ln < 63 ? ln : 63] = 0;
	bprintf("[BOOT] default config: %s\n", confname);

	conf_node = node_child(&f, cfg, confname);
	if (!conf_node) { bprintf("[BOOT] config node %s not found\n", confname); return -1; }

	v = node_prop(&f, conf_node, "kernel", &ln);
	if (!v) return -1;
	bw_memcpy(kname, v, ln < 63 ? ln : 63); kname[ln < 63 ? ln : 63] = 0;
	v = node_prop(&f, conf_node, "fdt", &ln);
	if (!v) return -1;
	bw_memcpy(fname, v, ln < 63 ? ln : 63); fname[ln < 63 ? ln : 63] = 0;
	bprintf("[BOOT] kernel=%s fdt=%s\n", kname, fname);

	images = fdt_path(&f, "/images");
	if (!images) return -1;

	/* fdt data: must be in place BEFORE the kernel starts */
	img = node_child(&f, images, fname);
	if (!img) { bprintf("[BOOT] fdt image %s not found\n", fname); return -1; }
	v = node_prop(&f, img, "data", &ln);
	if (!v) { bprintf("[BOOT] no fdt data\n"); return -1; }
	dlen = ln;
	bw_memcpy((void *)FDT_LOAD_ADDR, v, dlen < 0x20000 ? dlen : 0x20000);
	bprintf("[BOOT] fdt %lu bytes @0x%x\n", dlen, FDT_LOAD_ADDR);

	/* kernel data */
	img = node_child(&f, images, kname);
	if (!img) { bprintf("[BOOT] kernel image %s not found\n", kname); return -1; }
	v = node_prop(&f, img, "data", &ln);
	if (!v) { bprintf("[BOOT] no kernel data\n"); return -1; }
	{
		uint32_t kdata_len = ln;
		const uint8_t *lv = node_prop(&f, img, "load", &ln);
		uintptr_t load = fdt_addr(lv, lv ? ln : 0, KERNEL_LOAD_ADDR);
		const uint8_t *ev = node_prop(&f, img, "entry", &ln);
		uintptr_t entry = fdt_addr(ev, ev ? ln : 0, load);
		if (!load || !entry) {
			bprintf("[BOOT] bad load/entry in FIT\n"); return -1;
		}
		klen = KERNEL_MAX_SIZE;
		if (gunzip_inflate(v, kdata_len, (uint8_t *)load, &klen) != 0) {
			bprintf("[BOOT] kernel inflate failed\n"); return -1;
		}
		bprintf("[BOOT] kernel inflated %lu bytes @0x%x\n", klen, (unsigned)load);
		bprintf("[BOOT] jumping to kernel @0x%x, fdt @0x%x\n",
		        (unsigned)entry, FDT_LOAD_ADDR);
		jump_kernel(entry, load, FDT_LOAD_ADDR);
		return 0; /* not reached */
	}
}

/* Extract the fdt subimage blob (offset/len) from a raw FIT. */
int fit_extract_fdt(const uint8_t *fit, uint32_t fit_len, uint32_t *off_out, uint32_t *len_out)
{
	struct fdt f;
	const uint8_t *cfg, *v, *conf_node, *images, *img;
	uint32_t ln;
	char confname[64], fname[64];

	if (fit_len < 64 || be32(fit) != FDT_MAGIC)
		return -1;
	f.base = fit;
	f.off_dt = be32(fit + 8);
	f.off_str = be32(fit + 12);
	cfg = fdt_path(&f, "/configurations");
	if (!cfg) return -1;
	v = node_prop(&f, cfg, "default", &ln);
	if (!v) return -1;
	bw_memcpy(confname, v, ln < 63 ? ln : 63);
	confname[ln < 63 ? ln : 63] = 0;
	conf_node = node_child(&f, cfg, confname);
	if (!conf_node) return -1;
	v = node_prop(&f, conf_node, "fdt", &ln);
	if (!v) return -1;
	bw_memcpy(fname, v, ln < 63 ? ln : 63);
	fname[ln < 63 ? ln : 63] = 0;
	images = fdt_path(&f, "/images");
	if (!images) return -1;
	img = node_child(&f, images, fname);
	if (!img) return -1;
	v = node_prop(&f, img, "data", &ln);
	if (!v) return -1;
	*off_out = (uint32_t)(v - fit);
	*len_out = ln;
	return 0;
}

/* Conservative layout: check whether a valid raw FIT exists at the single
 * fixed boot address (board.fit_phys = 0x7700000). */
int fit_has_system(void)
{
	uint8_t *fit = (uint8_t *)FIT_BUF_ADDR;
	const struct loader_board *bd = board_get();
	uint32_t m, t;

	if (nand_read_page(bd->fit_phys / NAND_BLOCK_SIZE, 0, fit) != 0)
		return 0;
	m = be32(fit);
	t = be32(fit + 4);
	return (m == FDT_MAGIC && t >= 64 && t <= bd->fit_max_size);
}

int fit_boot(void)
{
	uint8_t *fit = (uint8_t *)FIT_BUF_ADDR;
	const struct loader_board *bd = board_get();
	uint32_t fit_phys = bd->fit_phys;
	uint32_t total, pg, npg;

	bprintf("[BOOT] reading FIT from 0x%x...\n", fit_phys);
	{
		uint32_t blk = fit_phys / NAND_BLOCK_SIZE;
		npg = 128; /* 256 KiB first pass */
		for (pg = 0; pg < npg; pg++) {
			if (nand_read_page(blk + pg / NAND_PAGES_PER_BLK,
			                   pg % NAND_PAGES_PER_BLK,
			                   fit + pg * NAND_PAGE_SIZE) != 0) {
				bprintf("[BOOT] FIT read fail pg=%u\n", pg);
				return -1;
			}
		}
	}
	if (be32(fit) != FDT_MAGIC) {
		bprintf("[BOOT] no FIT at 0x%x: %08x\n", fit_phys, be32(fit));
		return -1;
	}
	total = be32(fit + 4);
	if (total < 64 || total > bd->fit_max_size) {
		bprintf("[BOOT] bad FIT size %u\n", total);
		return -1;
	}
	if (total > 128 * NAND_PAGE_SIZE) {
		uint32_t blk = fit_phys / NAND_BLOCK_SIZE;
		for (pg = 128, npg = (total + NAND_PAGE_SIZE - 1) / NAND_PAGE_SIZE;
		     pg < npg; pg++) {
			if (nand_read_page(blk + pg / NAND_PAGES_PER_BLK,
			                   pg % NAND_PAGES_PER_BLK,
			                   fit + pg * NAND_PAGE_SIZE) != 0)
				return -1;
		}
	}
	return fit_boot_from_mem(fit);
}

/* Boot a FIT already in memory (e.g. uploaded for RAM boot). */
int fit_boot_ram(void *fit_addr)
{
	return fit_boot_from_mem((uint8_t *)fit_addr);
}
