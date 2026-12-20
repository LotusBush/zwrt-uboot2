// SPDX-License-Identifier: GPL-2.0+
/*
 * ZX27913x (skd848) boot framework -- the boot modes of the reference
 * third-party U-Boot, carried over from the earlier skd848 framework:
 *
 *   0. boot the system
 *   1. web recovery  (HTTP upload)
 *   3. command line
 *   4. reboot
 *
 * Five second countdown: any key press stops it and enables arrow-key
 * navigation; ENTER selects, digits 0-4 select directly.  Holding the
 * reset/restore key (gpio0.0, active low) for two seconds at any time
 * during the countdown enters the web recovery service.
 */
#include <command.h>
#include <env.h>
#include <fdtdec.h>
#include <image.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <mtd.h>
#include <nand.h>
#include <linux/mtd/rawnand.h>
#include <asm/system.h>
extern u64 zx_saved_vbar_el3;
extern u32 zx_saved_vbar0, zx_saved_vbar400;

extern void denali_set_dma(struct mtd_info *mtd, bool enable);
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "boot_menu.h"
#include "failsafe/failsafe.h"
#include "failsafe/led.h"
#include "failsafe/storage.h"

#define ZX_MENU_TIMEOUT_SEC	5
#define ZX_KEY_SETTLE_MS	50
#define ZX_RESET_HOLD_MS	2000
#define ZX_SLOT_HEADER		0x1e0

/* ZWRT sg350h layout (zx279133-star-sg350h.dts): kernel1 is fixed. */
#define SG350H_KERNEL1_OFF	0x02200000
#define SG350H_KERNEL1_SIZE	0x02000000

#define KEY_ESC			0x1b
#define KEY_ENTER		0x0d
#define KEY_ENTER2		0x0a
#define ARROW_UP		1
#define ARROW_DOWN		2
#define ZX_KEY_RESET		(-2)

void denali_zx_restore(void);
void zx_el3_irq_selftest(void);
void zx_pio_probe(void);

static inline u32 zx_be32(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) |
	       ((u32)p[2] << 8) | (u32)p[3];
}

static inline void zx_put_be32(u8 *p, u32 v)
{
	p[0] = v >> 24;
	p[1] = v >> 16;
	p[2] = v >> 8;
	p[3] = v;
}

static const char *const zx_menu_items[] = {
	"Boot system",
	"Web recovery   (HTTP upload)",
	"Command line   (U-Boot shell)",
	"Reboot",
};

#define ZX_MENU_COUNT	ARRAY_SIZE(zx_menu_items)

static void zx_menu_draw(int sel, int remain)
{
	int i;

	printf("\033[2J\033[H");
	printf("\n");
	printf("  SG350H Boot Menu  (ZX279133)\n");
	printf("  ========================================\n");
	for (i = 0; i < ZX_MENU_COUNT; i++)
		printf("  %c [%d] %s\n", i == sel ? '>' : ' ', i,
		       zx_menu_items[i]);
	printf("  ========================================\n");
	if (remain >= 0)
		printf("  Booting system in %d s  (press any key to stop)\n",
		       remain);
	else
		printf("  UP/DOWN to move, ENTER to select (or press 0-3)\n");
}

/*
 * Read one byte, return -1 on timeout.  While waiting for a key, keep
 * watching the reset key so a two second press enters web recovery.
 */
static int zx_key_get(int timeout_ms, int *held_ms)
{
	ulong start = get_timer(0);

	while (get_timer(start) < timeout_ms) {
		if (tstc())
			return getchar();
		if (held_ms) {
			if (rtk_board_reset_held()) {
				*held_ms += 5;
				if (*held_ms >= ZX_RESET_HOLD_MS)
					return ZX_KEY_RESET;
			} else {
				*held_ms = 0;
			}
		}
		mdelay(5);
	}

	return -1;
}

/* Parse an ESC [ A / ESC [ B sequence */
static int zx_key_arrow(void)
{
	int c;

	if (zx_key_get(100, NULL) != '[')
		return 0;
	c = zx_key_get(100, NULL);
	if (c == 'A')
		return ARROW_UP;
	if (c == 'B')
		return ARROW_DOWN;

	return 0;
}

/*
 * Read the flash directly.  rtk_mtd_read() checks bad blocks first, which
 * makes the nand core build its flash BBT (nand_block_checkbad ->
 * scan_bbt) and that walks the whole chip: far too slow at boot.  The
 * bootloader never needs the BBT to load the kernel slot.
 */
static int zx_nand_read(struct mtd_info *mtd, u64 off, void *buf, size_t len)
{
	size_t retlen = 0;
	int ret;

	ret = mtd_read(mtd, off, len, &retlen, buf);
	if (ret == -EUCLEAN && retlen == len)
		ret = 0;
	if (!ret && retlen != len)
		ret = -EIO;

	return ret;
}

/*
 * Probe a few fixed offsets.  Each probe reads one full page so it uses the
 * aligned buffer directly (the sub-page path bounces through chip buffers).
 */
/*
 * Scan every erase block for a ZTE slot FIT header.  When both the fixed
 * kernel1 slot and the reclaimed slot are empty, locate where a valid
 * 99999999.. + FIT actually lives on this particular chip.
 */
static void zx_scan_fit_slots(struct mtd_info *mtd, unsigned char *page)
{
	static const u8 slot_magic[16] = {
		0x99, 0x99, 0x99, 0x99, 0x44, 0x44, 0x44, 0x44,
		0x55, 0x55, 0x55, 0x55, 0xaa, 0xaa, 0xaa, 0xaa,
	};
	u64 off;
	int found = 0, scanned = 0;

	puts("  [BOOT] scanning flash for ZTE FIT slots...");
	for (off = 0; off < mtd->size; off += mtd->erasesize) {
		size_t rl = 0;
		int r;

		memset(page, 0, mtd->writesize);
		r = mtd_read(mtd, off, mtd->writesize, &rl, page);
		scanned++;
		if (!(scanned % 256))
			putc('.');
		if (r == -EUCLEAN && rl == mtd->writesize)
			r = 0;
		if (r || rl != mtd->writesize)
			continue;
		if (!memcmp(page, slot_magic, sizeof(slot_magic))) {
			printf("\n  [BOOT] FIT slot @ 0x%llx fit@0x1e0=%02x%02x%02x%02x\n",
			       (unsigned long long)off,
			       page[0x1e0], page[0x1e1], page[0x1e2], page[0x1e3]);
			found++;
		}
	}
	printf("\n  [BOOT] scan done: %d slot(s) in %d blocks\n", found, scanned);
}

static void zx_probe_slots(struct mtd_info *mtd, unsigned char *page)
{
	static const u32 offs[] = {
		0x00000000, 0x00600000, 0x02200000, 0x03200000,
	};
	unsigned int i, j;

	for (i = 0; i < ARRAY_SIZE(offs); i++) {
		size_t rl = 0;
		int r;

		memset(page, 0, mtd->writesize);
		r = mtd_read(mtd, offs[i], mtd->writesize, &rl, page);
		printf("  [BOOT] probe 0x%08x: r=%d len=%zu :", offs[i], r, rl);
		for (j = 0; j < 16; j++)
			printf(" %02x", page[j]);
		printf("\n");
	}
}

/*
 * Boot the system: the ZWRT FIT in the kernel1 slot behind its 480B header.
 * Reads are page aligned and page sized on purpose: a partial page would
 * take the nand bounce-buffer path, which returns zeros here.
 */

static void zx_dump_vec(const char *tag, ulong base)
{
	int k;

	printf("  [BOOT] %s @%08lx:", tag, base);
	for (k = 0; k < 16; k++)
		printf(" %08x", *(volatile u32 *)(base + k * 0x80));
	printf("\n");
}

static ulong zx_scan_el3_vectors(void)
{
	ulong addr, pick = 0;
	int found = 0;

	for (addr = 0x9c000000UL; addr < 0xa0000000UL; addr += 0x800) {
		volatile u32 *p = (volatile u32 *)addr;
		int cnt = 0, k, nop = 0, psci = 1;

		for (k = 0; k < 16; k++)
			if ((p[k * 0x20] & 0xfc000000) == 0x14000000)
				cnt++;
		if (cnt >= 3)
			printf("  [BOOT] vec-like @0x%lx cnt=%d\n", addr, cnt);
		/* vendor psci vector table: b at 0,1,2 and 15, nop elsewhere */
		if ((p[0x00] & 0xfc000000) != 0x14000000 ||
		    (p[0x20] & 0xfc000000) != 0x14000000 ||
		    (p[0x40] & 0xfc000000) != 0x14000000 ||
		    (p[0x3c0] & 0xfc000000) != 0x14000000)
			psci = 0;
		for (k = 3; k < 15; k++)
			if (p[k * 0x20] == 0xd503201f)
				nop++;
		if (psci && nop == 12) {
			printf("  [BOOT] psci-vectors @0x%lx\n", addr);
			if (!pick)
				pick = addr;
			found = 1;
		}
	}
	if (!found)
		printf("  [BOOT] no psci vector table in 0x9c000000..0xa0000000\n");
	return pick;
}

static int zx_boot_system(void)
{
	static const u8 slot_magic[16] = {
		0x99, 0x99, 0x99, 0x99, 0x44, 0x44, 0x44, 0x44,
		0x55, 0x55, 0x55, 0x55, 0xaa, 0xaa, 0xaa, 0xaa,
	};
	static const u8 fit_magic[4] = { 0xd0, 0x0d, 0xfe, 0xed };
	unsigned char *buf = (unsigned char *)CONFIG_SYS_LOAD_ADDR;
	struct mtd_info *mtd;
	u32 total, len, done, chunk;
	int ret, i;

	/* kernel1 sits at a fixed offset; no partition table needed. */
	mtd = get_nand_dev_by_index(0);
	if (!mtd) {
		puts("  [BOOT] no NAND device\n");
		return -ENODEV;
	}
	printf("  [BOOT] kernel1 at 0x%x; reading the first page\n",
	       SG350H_KERNEL1_OFF);
	ret = zx_nand_read(mtd, SG350H_KERNEL1_OFF, buf, mtd->writesize);
	if (ret) {
		printf("  [BOOT] reading the kernel1 slot failed (%d)\n", ret);
		return ret;
	}
	if (memcmp(buf, slot_magic, sizeof(slot_magic)) ||
	    memcmp(buf + ZX_SLOT_HEADER, fit_magic, sizeof(fit_magic))) {
		printf("  [BOOT] kernel1 does not hold a ZTE slot FIT image\n");
		printf("  [BOOT] head:");
		for (i = 0; i < 16; i++)
			printf(" %02x", buf[i]);
		printf("  fit@0x1e0:");
		for (i = 0; i < 4; i++)
			printf(" %02x", buf[ZX_SLOT_HEADER + i]);
		printf("\n");
		printf("  [BOOT] mtd writesize=%u erasesize=%u size=%llu\n",
		       mtd->writesize, mtd->erasesize,
		       (unsigned long long)mtd->size);
		{
			struct nand_chip *c = mtd_to_nand(mtd);

			printf("  [BOOT] ecc size=%u strength=%u bytes=%u mode=%d\n",
			       c->ecc.size, c->ecc.strength, c->ecc.bytes,
			       c->ecc.mode);
		}
		zx_probe_slots(mtd, buf);
		zx_scan_fit_slots(mtd, buf);
		return -EINVAL;
	}
	total = fdt_totalsize(buf + ZX_SLOT_HEADER);
	if (total < 0x100 || total > SG350H_KERNEL1_SIZE - ZX_SLOT_HEADER) {
		printf("  [BOOT] kernel1 FIT size %u looks wrong\n", total);
		return -EINVAL;
	}
	len = (ZX_SLOT_HEADER + total + mtd->writesize - 1) &
	      ~(mtd->writesize - 1);
	printf("  [BOOT] reading the slot (%u bytes)\n", len);
	for (done = mtd->writesize; done < len; done += chunk) {
		chunk = min_t(u32, len - done, 1024 * 1024);
		ret = zx_nand_read(mtd, SG350H_KERNEL1_OFF + done, buf + done,
				   chunk);
		if (ret)
			break;
		putc('.');
	}
	putc('\n');
	if (ret) {
		printf("  [BOOT] reading the kernel1 FIT failed (%d)\n", ret);
		return ret;
	}
	puts("  [BOOT] FIT read back\n");
	{
		const void *f = buf + ZX_SLOT_HEADER;
		const u8 *fb = f;

		printf("  [BOOT] fdt hdr:");
		for (i = 0; i < 40; i++)
			printf(" %02x", fb[i]);
		printf("\n  [BOOT] fdt tot=%u u=%u ver=%u comp=%u offs=%u ssz=%u offstr=%u strsz=%u hdr=%d\n",
		       fdt_totalsize(f), (unsigned)fdt_totalsize(f),
		       fdt_version(f), fdt_last_comp_version(f),
		       fdt_off_dt_struct(f), fdt_size_dt_struct(f),
		       fdt_off_dt_strings(f), fdt_size_dt_strings(f),
		       fdt_check_header(f));
	}
	/*
	 * ZTE's kernel1 FIT has two extra words inserted at 0x20, so the real
	 * size_dt_strings/size_dt_struct sit at 0x28/0x2c.  libfdt rejects the
	 * header; normalise it in place (move the sizes back, clear rsvmap).
	 */
	{
		u8 *f = buf + ZX_SLOT_HEADER;
		u32 totalsz = zx_be32(f + 0x04);
		u32 off_struct = zx_be32(f + 0x08);
		u32 off_strings = zx_be32(f + 0x0c);
		u32 sz_strings = zx_be32(f + 0x20);
		u32 sz_struct = zx_be32(f + 0x24);
		u32 alt_strings = zx_be32(f + 0x28);
		u32 alt_struct = zx_be32(f + 0x2c);

		if ((sz_strings > totalsz || sz_struct > totalsz) &&
		    alt_strings && alt_strings < totalsz &&
		    alt_struct && alt_struct == off_strings - off_struct) {
			zx_put_be32(f + 0x20, alt_strings);
			zx_put_be32(f + 0x24, alt_struct);
			/*
			 * The 8-byte insert at 0x20 shifted all following data
			 * by +8, but the stored offsets are pre-shift values.
			 */
			zx_put_be32(f + 0x08, off_struct + 8);
			zx_put_be32(f + 0x0c, off_strings + 8);
			zx_put_be32(f + 0x10, zx_be32(f + 0x10) + 8);
			memset(f + 0x28, 0, 24);
			printf("  [BOOT] ZTE FIT header normalised (strings=%u struct=%u offs+8)\n",
			       alt_strings, alt_struct);
		}
	}
	{
		u8 *f = buf + ZX_SLOT_HEADER;
		u32 off_strings = zx_be32(f + 0x0c);
		int fc = fdt_check_full(f, total);
		u32 j;

		printf("  [BOOT] fdt_check_full=%d memrsv=%d\n", fc,
		       fdt_num_mem_rsv(f));
		if (fc) {
			const char *rn;
			int rl = 0;

			printf("  [BOOT] dt bytes@38:");
			for (i = 0; i < 96; i++)
				printf(" %02x", f[0x38 + i]);
			printf("\n");
			rn = fdt_get_name(f, 0, &rl);
			printf("  [BOOT] root name len=%d name='%s'\n",
			       rl, rn ? rn : "(null)");
		}
		if (fc) {
			for (j = 0x28; j < 0x80; j++) {
				if (zx_be32(f + j) == 0x00000001 &&
				    zx_be32(f + j + 4) == 0x00000000) {
					zx_put_be32(f + 0x08, j);
					zx_put_be32(f + 0x24, off_strings - j);
					fc = fdt_check_full(f, total);
					printf("  [BOOT] try dt=0x%x -> %d\n", j, fc);
					if (!fc) {
						printf("  [BOOT] using dt=0x%x\n", j);
						break;
					}
					if (j == 0x40) {
						int o = 0, nx = 0, n = 0;
						u32 tg = 0;

						printf("  [BOOT] walk dt=0x40:\n");
						while (n < 64) {
							tg = fdt_next_tag(f, o, &nx);
							printf("    off=0x%x tag=0x%x next=%d",
							       o, tg, nx);
							if (tg == FDT_BEGIN_NODE) {
								int nl = 0;
								const char *nm = fdt_get_name(f, o, &nl);

								printf(" name='%s'(%d)",
								       nm ? nm : "?", nl);
							} else if (tg == FDT_PROP) {
								const char *pn = NULL;
								int pe = 0;
								u32 plen = zx_be32(f + 0x40 + o + 4);
								u32 pname = zx_be32(f + 0x40 + o + 8);

								fdt_getprop_by_offset(f, o, &pn, &pe);
								printf(" len=0x%x nameoff=0x%x prop='%s'(e=%d)",
								       plen, pname, pn ? pn : "?", pe);
							}
							printf("\n");
							if (nx < 0 || tg == FDT_END)
								break;
							o = nx;
							n++;
						}
						if (nx < 0) {
							u32 k;

							printf("  [BOOT] bad bytes@blob+0x%x:",
							       0x40 + o);
							for (k = 0; k < 32; k++)
								printf(" %02x", f[0x40 + o + k]);
							printf("\n");
						}
					}
				}
			}
		}
		if (fc)
			printf("  [BOOT] fdt struct still invalid (%d)\n", fc);
	}
	ret = fit_check_format(buf + ZX_SLOT_HEADER, total);
	if (ret)
		printf("  [BOOT] FIT check %d; calling bootm anyway\n", ret);
	if (current_el() == 3) {
		u64 vnow = 0;

		printf("  [BOOT] saved vbar_el3=0x%llx\n",
		       (unsigned long long)zx_saved_vbar_el3);
		if (zx_saved_vbar_el3 && zx_saved_vbar_el3 != ~0ULL)
			asm volatile("msr vbar_el3, %0"
				     : : "r"(zx_saved_vbar_el3));
		asm volatile("mrs %0, vbar_el3" : "=r"(vnow));
		printf("  [BOOT] vbar_el3 now=0x%llx vec+0=%08x vec+400=%08x\n",
		       (unsigned long long)vnow,
		       *(volatile u32 *)(zx_saved_vbar_el3),
		       *(volatile u32 *)(zx_saved_vbar_el3 + 0x400));
		printf("  [BOOT] early vec+0=%08x vec+400=%08x 9ff70000=%08x+400=%08x\n",
		       zx_saved_vbar0, zx_saved_vbar400,
		       *(volatile u32 *)(0x9ff70000UL),
		       *(volatile u32 *)(0x9ff70400UL));
		zx_dump_vec("vecA", 0x9ff41000UL);
		zx_dump_vec("vecB", 0x9ff41800UL);
		{
			ulong pick = zx_scan_el3_vectors();

			if (pick) {
				printf("  [BOOT] switch vbar_el3 -> 0x%lx\n", pick);
				asm volatile("msr vbar_el3, %0" : : "r"(pick));
			}
		}
	}
	printf("  [BOOT] Booting kernel1 FIT (%u bytes) from 0x%lx\n", total,
	       (ulong)(buf + ZX_SLOT_HEADER));
	ret = run_commandf("bootm 0x%lx", (ulong)(buf + ZX_SLOT_HEADER));
	printf("  [BOOT] bootm failed (%d)\n", ret);

	return ret ? ret : -EIO;
}

static void zx_mode_web(void);

static void zx_mode_boot(void)
{
	int ret;

	printf("\n  [BOOT] Starting system...\n");
	printf("  [BOOT] running at EL%u\n", current_el());
	ret = zx_boot_system();
	if (!ret)
		return;
	/*
	 * Boot failed (no system flashed yet, or first boot after installing
	 * zwrt-uboot2 over the stock firmware before a ZWRT image exists):
	 * fall straight into Web recovery instead of parking on the menu, so
	 * the board is reachable at http://192.168.0.1/ to upload a system.
	 */
	printf("\n  [BOOT] Boot failed (%d); entering web recovery\n", ret);
	zx_mode_web();
}

static void zx_mode_web(void)
{
	int ret;

	printf("\n  [WEB] Web recovery mode\n");
	printf("  [WEB] Connect a LAN port, then open the management page\n");
	rtk_board_leds_web_flash();	/* blink 5s, then off, before HTTP/UBI starts */
	ret = rtk_web_failsafe_start();
	if (ret)
		printf("  [WEB] HTTP service failed (%d)\n", ret);
}

static bool zx_exit_to_cli;

static void zx_mode_run(int sel)
{
	switch (sel) {
	case 0:
		zx_mode_boot();
		break;
	case 1:
		zx_mode_web();
		break;
	case 2:
		printf("\n  [CMD] Command line\n");
		/* Keep autoboot from taking the failure path (bootcmd empty). */
		env_set("bootcmd", "true");
		zx_exit_to_cli = true;
		break;
	case 3:
		printf("\n  [BOOT] Rebooting...\n");
		do_reset(NULL, 0, 0, NULL);
		break;
	}
}

/* Boot framework entry: runs once from board_late_init(). */
void zx_boot_menu(void)
{
	int sel = 0;
	int remain = ZX_MENU_TIMEOUT_SEC;
	int held = 0;
	int key, arrow;

	mdelay(ZX_KEY_SETTLE_MS);
	if (rtk_board_reset_held()) {
		printf("\n  [BOOT] Recovery key held, entering web recovery\n");
		zx_mode_web();
	}

	zx_menu_draw(sel, remain);

	for (;;) {
		key = zx_key_get(1000, remain >= 0 ? &held : NULL);

		if (key == ZX_KEY_RESET) {
			printf("\n  [BOOT] Recovery key held for 2 s, entering web recovery\n");
			held = 0;
			zx_mode_web();
			remain = ZX_MENU_TIMEOUT_SEC;
			zx_menu_draw(sel, remain);
			continue;
		}

		if (key < 0) {
			if (remain < 0)
				continue;
			remain--;
			if (remain <= 0) {
				zx_mode_boot();
				held = 0;
				remain = ZX_MENU_TIMEOUT_SEC;
			}
			zx_menu_draw(sel, remain);
			continue;
		}

		/* any key stops the countdown */
		remain = -1;
		held = 0;

		if (key == KEY_ESC) {
			arrow = zx_key_arrow();
			if (arrow == ARROW_UP)
				sel = (sel + ZX_MENU_COUNT - 1) % ZX_MENU_COUNT;
			else if (arrow == ARROW_DOWN)
				sel = (sel + 1) % ZX_MENU_COUNT;
		} else if (key >= '0' && key <= '0' + ZX_MENU_COUNT - 1) {
			sel = key - '0';
			zx_menu_draw(sel, -1);
			zx_mode_run(sel);
			if (zx_exit_to_cli)
				return;
			remain = ZX_MENU_TIMEOUT_SEC;
		} else if (key == KEY_ENTER || key == KEY_ENTER2) {
			zx_menu_draw(sel, -1);
			zx_mode_run(sel);
			if (zx_exit_to_cli)
				return;
			remain = ZX_MENU_TIMEOUT_SEC;
		}

		zx_menu_draw(sel, remain);
	}
}

/*
 * Web recovery "启动系统" button: the failsafe service runs the command
 * "rtk_boot" (framework convention from rtl9617c-uboot).  Boot the ZWRT FIT
 * from kernel1 exactly like menu item [0] Boot system.
 */
static int do_rtk_boot(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	int ret = zx_boot_system();

	return ret ? CMD_RET_FAILURE : CMD_RET_SUCCESS;
}

U_BOOT_CMD(rtk_boot, 1, 0, do_rtk_boot, "boot ZWRT from kernel1", "");
