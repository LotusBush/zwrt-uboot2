/* SPDX-License-Identifier: GPL-2.0 */
#include "board.h"

/* SG350H (ZX279133, STAR) — third-party manufactured, no ZTE plaintext env
 * block.  Original zxboot boots our loader through the mtd1 env "bootcmd"
 * command (nand read from others free space + bootm); kernel1 holds ZWRT FIT
 * behind its 0x1e0 ZTE slot header. */
static const struct loader_board board_sg350h = {
	.name        = "SG350H (ZX279133)",
	.fit_phys    = 0x02200000UL,
	.fit_max_size= 0x01f00000UL,
	.fit_hdr_off = 0x1e0U,
	.has_env_block = 0,
	.flash_size  = 0x10000000UL,
	.loader_phys = 0x04300000UL,
	.loader_max  = 0x00480000UL,
	.kern_slots  = { 0x02200000UL },
	.kern_slot_size = { 0x02000000UL },
	.nr_kern_slots = 1,
};

const struct loader_board *board_get(void)
{
	return &board_sg350h;
}
