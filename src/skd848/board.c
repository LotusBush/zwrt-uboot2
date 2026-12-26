/* SPDX-License-Identifier: GPL-2.0 */
#include "board.h"

/* SKD848 (ZX279131, ZTE 131G) — third-party SDK device, SPI-NAND.
 * Kernel-slot mode only: vendor zxboot reads BootImageNum=0 in others
 * (mtd7) and boots the ZTE-slot loader (0x1e0 vendor header + FIT) in
 * kernel0 front 2 MiB (0x200000..0x400000).  kernel1 (0x2200000) holds the
 * WRT kernel FIT behind its 0x1e0 slot header; rootfs lives in the merged
 * UBI (ubiconcat0 30M + ubiconcat1a 12M + ubiconcat1b 160M), wlan 4M preserved.
 * Web recovery over the ZX279131 PP+switch Ethernet. */
static const struct loader_board board_skd848 = {
	.name        = "SKD848 (ZX279131)",
	.fit_phys    = 0x02200000UL,
	.fit_max_size= 0x01f00000UL,
	.fit_hdr_off = 0x1e0U,
	.has_env_block = 0,
	.flash_size  = 0x10000000UL,
	.loader_phys = 0x00200000UL,	/* kernel0 front 2 MiB ZTE slot */
	.loader_max  = 0x00200000UL,
	.loader_zte_slot = 1,
	.loader_env_boot = 0,

	.kern_slots  = { 0x02200000UL },
	.kern_slot_size = { 0x02000000UL },
	.nr_kern_slots = 1,
};

const struct loader_board *board_get(void)
{
	return &board_skd848;
}
