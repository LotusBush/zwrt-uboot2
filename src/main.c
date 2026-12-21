/* SPDX-License-Identifier: GPL-2.0 */
/* g7615-loader: standalone recovery/boot loader (full framework). */
#include "hw.h"
#include "fit.h"
#include "board.h"
#include "flash.h"

static uint32_t g_once = 0x474c4f41U;

static void print_menu(const struct loader_board *bd)
{
	bprintf("\n  %s Boot Menu\n", bd->name);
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

	/* Persist env for next boot — ONLY on boards that have the ZTE OEM
	 * plaintext env block. Third-party devices skip this entirely; the
	 * generic flash_write_blob() logic is reusable if they ever need it. */
	{
		const struct loader_board *bd = board_get();
		bprintf("[BOARD] %s\n", bd->name);
		if (bd->has_env_block) {
			int ret = flash_write_blob(bd->env_phys, bd->env_size,
			                           bd->env_template, bd->env_template_len,
			                           0xff);
			bprintf("[ENV] write template ret=%d crc=0x%08x\n", ret,
			        *(uint32_t *)bd->env_template);
		} else {
			bprintf("[ENV] board has no env block; skipped\n");
		}
	}

	print_menu(board_get());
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
