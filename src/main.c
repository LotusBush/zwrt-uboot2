/* SPDX-License-Identifier: GPL-2.0 */
/* g7615-loader: standalone recovery/boot loader (full framework). */
#include "hw.h"
#include "g7615_env_template.h"
#include "fit.h"

#define ENV_BLK   20U   /* 0x280000 / 0x20000 */
#define ENV_PAGES 64U   /* 128 KiB */

static uint32_t g_once = 0x474c4f41U;

/* Write byte-exact r19 env template: 0xff fill + 809-byte embedded template
 * (CRC32 at template[0..3] = 0x314ba83b). This makes the NEXT boot also
 * enter this loader. NO env_save() rebuild — that produced the wrong (2). */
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
		if (ret) { bprintf("[ENV] write fail p=%u ret=%d\n", p, ret); return ret; }
	}
	return 0;
}

static void env_persist(void)
{
	int ret = nand_erase_block(ENV_BLK);
	bprintf("[ENV] erase blk=%u ret=%d\n", ENV_BLK, ret);
	if (!ret) {
		ret = env_write_template();
		bprintf("[ENV] write template ret=%d crc=0x%08x\n",
			ret, *(uint32_t *)g7615_env_template);
	}
}

static void print_menu(void)
{
	bprintf("\n  G7615 Boot Menu  (ZX279132)\n");
	bprintf("  ========================================\n");
	bprintf("    [0] Boot system\n");
	bprintf("    [1] Web recovery\n");
	bprintf("    [2] Command line\n");
	bprintf("    [3] Reboot\n");
	bprintf("  ========================================\n");
	bprintf("  UP/DOWN to move, ENTER to select (or press 0-3)\n");
}

/* Read a single char from UART (polling). Returns -1 if none within timeout. */
static int uart_getc_timeout(uint64_t ms)
{
	uint64_t t0 = get_time_ms();
	while ((get_time_ms() - t0) < ms) {
		/* UART data-ready register for pl011 @0x10d0d000 */
		uint32_t fr = mmio_r32(0x10d0d000UL + 0x18);
		if (!(fr & (1U << 4)))  /* RXFE clear => data available */
			return (int)(mmio_r32(0x10d0d000UL + 0x00) & 0xff);
	}
	return -1;
}

int loader_main(int argc, char *const argv[])
{
	uint8_t id[4];
	int sel = 0;
	int key;

	(void)argc; (void)argv;
	if (g_once != 0x474c4f41U) return 0;
	g_once = 0;

	timer_init();
	if (nand_init(id) != 0) { bprintf("[G7615] NAND init FAILED\n"); return -1; }
	bprintf("\n[G7615] loader (NAND ID=%02x %02x %02x %02x)\n",
		id[0], id[1], id[2], id[3]);

	/* Persist env for next boot, before any boot/web action. */
	env_persist();

	print_menu();
	bprintf("  Auto boot in 5s...\n");
	key = uart_getc_timeout(5000);
	if (key >= '0' && key <= '3') sel = key - '0';

	bprintf("  -> selection %d\n", sel);
	switch (sel) {
	case 0:
		bprintf("[BOOT] Boot system\n");
		if (fit_boot() != 0)
			bprintf("[BOOT] boot failed; halting\n");
		break;
	case 1:
		bprintf("[WEB] Web recovery — not wired yet\n");
		break;
	case 2:
		bprintf("[CMD] Command line — not wired yet\n");
		break;
	case 3:
		bprintf("[BOOT] Rebooting...\n");
		soc_reset();
		break;
	}
	return 0;
}

/* Stubs: persistent state not used; force NAND-probe fallback. */
int zxbw_load_state(struct zxbw_state *st) { (void)st; return -1; }
int zxbw_save_state(const struct zxbw_state *st) { (void)st; return 0; }
