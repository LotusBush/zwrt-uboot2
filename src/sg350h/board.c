/* SPDX-License-Identifier: GPL-2.0 */
#include "board.h"

/* SG350H (ZX279133, STAR) — third-party SDK device: no env control needed.
 * Vendor zxboot reads BootImageNum=0 in others (mtd7) and boots the ZTE-slot
 * image (0x1e0 vendor header + FIT) in the loader slot = kernel0 front 2 MiB
 * (0x200000..0x400000).  kernel1 (0x2200000) holds the ZWRT FIT behind its
 * 0x1e0 ZTE slot header. */
static const struct loader_board board_sg350h = {
	.name        = "SG350H (ZX279133)",
	.fit_phys    = 0x02200000UL,
	.fit_max_size= 0x01f00000UL,
	.fit_hdr_off = 0x1e0U,
	.has_env_block = 0,
	.flash_size  = 0x10000000UL,
	.loader_phys = 0x00200000UL,
	.loader_max  = 0x00200000UL,
	.loader_zte_slot = 1,
	.kern_slots  = { 0x02200000UL },
	.kern_slot_size = { 0x02000000UL },
	.nr_kern_slots = 1,
};

const struct loader_board *board_get(void)
{
	return &board_sg350h;
}
