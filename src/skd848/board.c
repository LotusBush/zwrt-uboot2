/* SPDX-License-Identifier: GPL-2.0 */
#include "board.h"

/* SKD848 (ZX279131, ZTE 131G) — third-party SDK device, SPI-NAND.
 * Env-boot mode only: vendor U-Boot boots the legacy uImage loader placed
 * in the free area of "others" (mtd7) at 0x4300000 through the bootcmd we
 * install in the single 128 KiB env block at mtd1+0x180000.  The loader
 * boots the WRT kernel FIT in kernel1 (0x2200000, behind its 0x1e0 ZTE
 * slot header); rootfs lives in the merged UBI (whole kernel0 = ubiconcat0
 * + usercfg..plugin_data = ubiconcat1).  Web recovery over the ZX279131
 * PP+switch Ethernet. */
static const struct loader_board board_skd848 = {
	.name        = "SKD848 (ZX279131)",
	.fit_phys    = 0x02200000UL,
	.fit_max_size= 0x01f00000UL,
	.fit_hdr_off = 0x1e0U,
	.has_env_block = 0,
	.flash_size  = 0x10000000UL,
	.loader_phys = 0x04300000UL,	/* others (mtd7) + 1 MiB free area */
	.loader_max  = 0x00100000UL,
	.loader_zte_slot = 0,		/* raw legacy uImage for U-Boot bootm */
	.loader_env_boot = 1,		/* env bootcmd reads this area + bootm */
	.kern_slots  = { 0x02200000UL },
	.kern_slot_size = { 0x02000000UL },
	.nr_kern_slots = 1,
};

const struct loader_board *board_get(void)
{
	return &board_skd848;
}
