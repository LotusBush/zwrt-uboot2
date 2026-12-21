/* SPDX-License-Identifier: GPL-2.0 */
/* g7615-loader: standalone loader, phase 2 (menu + env write + NAND check) */
#include "hw.h"
#include "g7615_env_template.h"

#define ENV_BLK       20U   /* 0x280000 / 0x20000 */
#define ENV_PAGES     64U   /* 128 KiB = 64 pages */

static uint32_t g_once = 0x474c4f41U; /* "GLOA" */

/* Write the byte-exact r19 env template: 0xff fill + 809-byte template,
 * CRC32 (over [4:]) is already embedded at template[0..3]. */
static int env_write_template(void)
{
	static uint8_t blk[NAND_PAGE_SIZE];
	uint32_t p;
	int ret;

	for (p = 0; p < ENV_PAGES; p++) {
		uint32_t off = p * NAND_PAGE_SIZE;
		bw_memset(blk, 0xff, NAND_PAGE_SIZE);
		if (off < G7615_ENV_TEMPLATE_LEN) {
			uint32_t n = NAND_PAGE_SIZE;
			if (n > G7615_ENV_TEMPLATE_LEN - off)
				n = G7615_ENV_TEMPLATE_LEN - off;
			bw_memcpy(blk, g7615_env_template + off, n);
		}
		ret = nand_write_page(ENV_BLK, p, blk);
		if (ret) {
			bprintf("[ENV] write fail page=%u ret=%d\n", p, ret);
			return ret;
		}
	}
	return 0;
}

static void menu(void)
{
	bprintf("\n  G7615 Boot Menu  (ZX279132)\n");
	bprintf("  ========================================\n");
	bprintf("    [0] Boot system\n");
	bprintf("    [1] Web recovery\n");
	bprintf("    [2] Command line\n");
	bprintf("    [3] Reboot\n");
	bprintf("  ========================================\n");
	bprintf("  [phase-2 skeleton] boot/web not wired yet\n");
}

int loader_main(int argc, char *const argv[])
{
	uint8_t id[4];
	int ret;

	(void)argc; (void)argv;
	if (g_once != 0x474c4f41U) return 0;
	g_once = 0;

	timer_init();
	if (nand_init(id) != 0) { bprintf("[G7615] NAND init FAILED\n"); return -1; }
	bprintf("\n[G7615] loader phase-2 (NAND ID=%02x %02x %02x %02x)\n",
		id[0], id[1], id[2], id[3]);

	/* Erase env block then write byte-exact template */
	ret = nand_erase_block(ENV_BLK);
	bprintf("[ENV] erase blk=%u ret=%d\n", ENV_BLK, ret);
	if (!ret) {
		ret = env_write_template();
		bprintf("[ENV] write template ret=%d crc=0x%08x\n",
			ret, *(uint32_t *)g7615_env_template);
	}

	menu();
	return 0;
}

/* Stubs: persistent state not used; force NAND-probe fallback. */
int zxbw_load_state(struct zxbw_state *st) { (void)st; return -1; }
int zxbw_save_state(const struct zxbw_state *st) { (void)st; return 0; }
