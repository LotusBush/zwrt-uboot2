/* SPDX-License-Identifier: GPL-2.0 */
/* g7615-loader: standalone recovery/boot loader (full framework). */
#include "hw.h"
#include "fit.h"
#include "board.h"
#include "flash.h"

static uint32_t g_once = 0x474c4f41U;

/* UART (PL011-like, ZX279132): DR=0x04, FR=0x14, RXFE=bit4 */
#define U_FR 0x14
#define U_DR 0x04

static int uart_getc_poll(void)
{
	uint32_t fr = mmio_r32(UART0_BASE + U_FR);
	if (fr & (1U << 4))          /* RXFE set => no data */
		return -1;
	return (int)(mmio_r32(UART0_BASE + U_DR) & 0xff);
}

/* Hold the RESET key this long during the countdown to enter Web recovery. */
#define RESET_HOLD_MS 2000
#define KEY_RESET_HELD (-2)

static int menu_getkey(int timeout_ms, int *held_ms)
{
	uint64_t t0 = get_time_ms();
	for (;;) {
		int c = uart_getc_poll();
		if (c >= 0)
			return c;
		if (held_ms) {
			if (gpio_get(GPIO_BTN_RESET) == 0) {
				*held_ms += 5;
				if (*held_ms >= RESET_HOLD_MS)
					return KEY_RESET_HELD;
			} else {
				*held_ms = 0;
			}
		}
		if ((get_time_ms() - t0) >= (uint64_t)timeout_ms)
			return -1;
		mdelay(5);
	}
}

static const char *const menu_items[] = {
	"Boot system",
	"Web recovery   (HTTP upload)",
	"Command line   (U-Boot shell)",
	"Reboot",
};
#define MENU_COUNT 4

static void menu_draw(int sel, int remain)
{
	int i;
	bprintf("\033[2J\033[H");
	bprintf("\n");
	bprintf("  %s Boot Menu\n", hw_get_model_name());
	bprintf("  ========================================\n");
	for (i = 0; i < MENU_COUNT; i++)
		bprintf("  %c [%d] %s\n", i == sel ? '>' : ' ', i, menu_items[i]);
	bprintf("  ========================================\n");
	if (remain >= 0)
		bprintf("  Booting system in %d s  (press any key to stop)\n", remain);
	else
		bprintf("  UP/DOWN to move, ENTER to select (or press 0-3)\n");
	bprintf("  Hold RESET 2s for Web recovery\n");
}

static void run_mode(int sel)
{
	switch (sel) {
	case 0:
		bprintf("\n[BOOT] Boot system (t=%llu ms)\n",
		        (unsigned long long)get_time_ms());
		if (fit_boot() != 0) {
			bprintf("[BOOT] 0x2200000 无有效系统，直接进入 Web 恢复模式\n");
			run_mode(1);
		}
		break;
	case 1: {
		uint8_t mac[6];
		char sn[32];
		extern void bootweb_server_run(const uint8_t mac[6], const char *sn);
		bprintf("\n[WEB] Web recovery mode\n");
		bprintf("[WEB] Connect a LAN port, open http://192.168.0.1/\n");
		zxbw_get_identity(mac, sn);
		bootweb_server_run(mac, sn);
		break;
	}
	case 2:
		bprintf("\n[CMD] Command line - not wired yet\n");
		break;
	case 3:
		bprintf("\n[BOOT] Rebooting...\n");
		soc_reset();
		break;
	}
}

int loader_main(int argc, char *const argv[])
{
	uint8_t id[4];
	int sel = 0, remain = 5, key, held = 0;

	(void)argc; (void)argv;
	if (g_once != 0x474c4f41U) return 0;
	g_once = 0;

	{
		uint64_t el;
		__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
		bprintf("\n[SG350H] entry at EL%llu\n",
		        (unsigned long long)((el >> 2) & 3U));
	}
	{
		uint64_t el, sctlr = 0;
		__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
		el = (el >> 2) & 3U;
		if (el == 3) __asm__ volatile("mrs %0, SCTLR_EL3" : "=r"(sctlr));
		else if (el == 2) __asm__ volatile("mrs %0, SCTLR_EL2" : "=r"(sctlr));
		else __asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(sctlr));
		bprintf("[SG350H] SCTLR_EL%llu=0x%llx\n",
		        (unsigned long long)el, (unsigned long long)sctlr);
	}
	{ extern void loader_fault_init(void); loader_fault_init(); }
	bprintf("[SG350H] fault vectors ready\n");
	{ extern void loader_mmu_enable(void); loader_mmu_enable(); }
	bprintf("[SG350H] mmu enabled\n");
	timer_init();
	bprintf("[SG350H] timer init done\n");
	{ uint64_t t; extern uint64_t get_time_ms(void); t = get_time_ms();
	  bprintf("[SG350H] t=%llu ms: timer ready\n", (unsigned long long)t); }
	if (nand_init(id) != 0) { bprintf("[SG350H] NAND init FAILED\n"); return -1; }
	{ extern uint64_t get_time_ms(void);
	  bprintf("[SG350H] t=%llu ms: NAND init done\n",
	          (unsigned long long)get_time_ms()); }
	bprintf("\n[SG350H] loader (NAND UI=%02x%02x%02x%02x)\n",
		id[0], id[1], id[2], id[3]);

	{
		const struct loader_board *bd = board_get();
		bprintf("[BOARD] %s\n", bd->name);
		if (bd->has_env_block) {
			int ret = flash_write_blob(bd->env_phys, bd->env_size,
			                           bd->env_template, bd->env_template_len,
			                           0xff);
			bprintf("[ENV] write template ret=%d crc=0x%08x\n", ret,
			        *(uint32_t *)bd->env_template);
		}
	}

	gpio_config_input(GPIO_BTN_RESET);
	bprintf("[KEY] reset=%d (1=released, 0=pressed)\n",
	        gpio_get(GPIO_BTN_RESET));

	menu_draw(sel, remain);
	for (;;) {
		key = menu_getkey(1000, remain >= 0 ? &held : NULL);
		if (key == KEY_RESET_HELD) {
			bprintf("\n[BOOT] RESET key held 2s -> Web recovery\n");
			held = 0;
			remain = -1;
			run_mode(1);
			remain = 5;
			menu_draw(sel, remain);
			continue;
		}
		if (key < 0) {
			if (remain >= 0) {
				remain--;
				if (remain <= 0) {
					menu_draw(sel, -1);
					run_mode(sel);
					remain = 5;
				}
				menu_draw(sel, remain);
			}
			continue;
		}

		/* any key stops the countdown */
		remain = -1;

		if (key == 0x1b) { /* ESC -> arrow sequence ESC [ A/B */
			if (menu_getkey(100, NULL) == '[') {
				int c = menu_getkey(100, NULL);
				if (c == 'A') sel = (sel + MENU_COUNT - 1) % MENU_COUNT;
				else if (c == 'B') sel = (sel + 1) % MENU_COUNT;
			}
			menu_draw(sel, remain);
			continue;
		}
		if (key >= '0' && key <= '0' + MENU_COUNT - 1) {
			sel = key - '0';
			menu_draw(sel, -1);
			run_mode(sel);
			remain = 5;
			menu_draw(sel, remain);
			continue;
		}
		if (key == '\r' || key == '\n') {
			menu_draw(sel, -1);
			run_mode(sel);
			remain = 5;
			menu_draw(sel, remain);
			continue;
		}
		menu_draw(sel, remain);
	}
	return 0;
}
