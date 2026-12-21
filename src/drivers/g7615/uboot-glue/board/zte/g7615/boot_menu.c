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
#include <asm/system.h>
extern u64 zx_saved_vbar_el3;
extern u32 zx_saved_vbar0, zx_saved_vbar400;

#include <stdio.h>
#include <string.h>
#include <time.h>
#include "boot_menu.h"
#include "failsafe/failsafe.h"
#include "failsafe/recovery.h"
#include "failsafe/led.h"
#include "failsafe/storage.h"

#define ZX_MENU_TIMEOUT_SEC	5
#define ZX_KEY_SETTLE_MS	50
#define ZX_RESET_HOLD_MS	2000
/*
 * G7615 hard constraints (ZWRT zte_g7615 sysupgrade image, verified):
 *  - ZWRT's FIT lives in the "kernel" MTD partition at 0x07700000 (8 MiB),
 *    as a RAW 64-bit FIT (d00dfeed at offset 0, totalsize ~7.2 MiB,
 *    configuration node conf@132SG). ZWRT writes kernel -> "kernel" MTD
 *    and rootfs -> shared "ubi" (dynamic rootfs/rootfs_data) at 0x07f00000.
 *  - bootm must use #conf@132SG; 32-bit FIT from other ZX279133 models
 *    causes "do_sync exception" on this SoC.
 *  - G7615 stock zxboot validates RSA-2048 + AES encrypted FIT, so the stock
 *    U-Boot cannot boot third-party images; ZWRT ships a PLAIN 64-bit FIT
 *    (no ZTE slot header) and our loader bootm's it directly. Do NOT wrap it
 *    in the SG350H ZTE slot header (0x1e0).
 *  - our loader occupies the unused tail of the "others" partition
 *    (0x301000..0x500000); page 0 keeps the stock BootImageNum text and
 *    kernel1 (0x1700000, OEM main system) is never touched, so official
 *    ZWRT DTS (which leaves others read-only) needs no change.
 */
#define G7615_KERNEL_OFF	0x07700000
#define G7615_KERNEL_SIZE	0x00800000
#define G7615_FIT_LOAD		0x88000000UL
#define G7615_FIT_CONF		"#conf@132SG"

#define KEY_ESC			0x1b
#define KEY_ENTER		0x0d
#define KEY_ENTER2		0x0a
#define ARROW_UP		1
#define ARROW_DOWN		2
#define ZX_KEY_RESET		(-2)

void denali_zx_restore(void);
void zx_el3_irq_selftest(void);
void zx_pio_probe(void);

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
	printf("  G7615 Boot Menu  (ZX279132)\n");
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

static int zx_boot_system(void)
{
	unsigned char *buf = (unsigned char *)G7615_FIT_LOAD;
	struct mtd_info *mtd;
	const u8 fit_magic[4] = { 0xd0, 0x0d, 0xfe, 0xed };
	u32 total, len, done, chunk;
	int ret;

	mtd = get_mtd_device_nm("spi-nand0");
	if (!mtd) {
		puts("  [BOOT] no NAND device\n");
		return -ENODEV;
	}

	/* Read the first page to get the FIT total size. */
	ret = zx_nand_read(mtd, G7615_KERNEL_OFF, buf, mtd->writesize);
	if (ret) {
		printf("  [BOOT] read kernel @0x%x failed (%d)\n",
		       G7615_KERNEL_OFF, ret);
		return ret;
	}
	if (memcmp(buf, fit_magic, sizeof(fit_magic))) {
		printf("  [BOOT] kernel @0x%x is not a raw FIT:\n",
		       G7615_KERNEL_OFF);
		printf("  ");
		for (int i = 0; i < 16; i++)
			printf(" %02x", buf[i]);
		printf("\n");
		return -EINVAL;
	}

	total = fdt_totalsize(buf);
	if (total < 0x100 || total > G7615_KERNEL_SIZE) {
		printf("  [BOOT] FIT size %u looks wrong\n", total);
		return -EINVAL;
	}
	len = ALIGN(total, mtd->writesize);
	printf("  [BOOT] kernel FIT @0x%x: %u bytes, load 0x%lx\n",
	       G7615_KERNEL_OFF, total, G7615_FIT_LOAD);

	for (done = mtd->writesize; done < len; done += chunk) {
		chunk = min_t(u32, len - done, 1024 * 1024);
		ret = zx_nand_read(mtd, G7615_KERNEL_OFF + done, buf + done,
				   chunk);
		if (ret) {
			printf("  [BOOT] FIT read failed at 0x%x (%d)\n",
			       G7615_KERNEL_OFF + done, ret);
			return ret;
		}
		putc('.');
	}
	putc('\n');

	ret = fit_check_format(buf, total);
	if (ret) {
		printf("  [BOOT] FIT check failed (%d)\n", ret);
		return ret;
	}

	printf("  [BOOT] bootm 0x%lx%s\n", G7615_FIT_LOAD, G7615_FIT_CONF);
	ret = run_commandf("bootm 0x%lx%s", G7615_FIT_LOAD, G7615_FIT_CONF);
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

	/* Stock U-Boot's do_settings re-serialises the env sorted by key on
	 * every boot, which moves ".flags=bootcmd:sr" BEFORE bootcmd; the
	 * stock then stops honouring our bootcmd and restores the OEM one on
	 * the following boot (observed: env bytes stay valid, order changes,
	 * .flags ends up first).  BootWeb survives by rewriting the env on
	 * every entry: put bootcmd back and move .flags after it again so the
	 * next boot reads the good order.  Do the same here. */
	{
		int eret = g7615_env_set_bootcmd();

		if (eret)
			printf("[ENV] rewrite failed (%d)\n", eret);
	}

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

U_BOOT_CMD(rtk_boot, 1, 0, do_rtk_boot, "boot ZWRT from kernel FIT (conf@132SG)", "");
