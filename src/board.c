/* SPDX-License-Identifier: GPL-2.0 */
#include "board.h"
#include "g7615_env_template.h"

/* G7615 (ZX279132) — ZTE-manufactured, encrypted stock U-Boot.
 * Has the plaintext env block at 0x280000; ZWRT raw FIT at 0x7700000. */
static const struct loader_board board_g7615_oem = {
	.name        = "G7615 (ZX279132, ZTE OEM encrypted)",
	.fit_phys    = 0x07700000UL,
	.fit_max_size= 0x01f00000UL,
	.has_env_block = 1,
	.env_phys    = 0x00280000UL,
	.env_size    = 0x00020000UL,
	.env_template= g7615_env_template,
	.env_template_len = G7615_ENV_TEMPLATE_LEN,
	.flash_size  = 0x10000000UL,
	.loader_phys = 0x00320000UL,
	.loader_max  = 0x001e0000UL,
	/* Boot/FIT probe order: OEM kernel1, OEM kernel2, ZWRT official kernel.
	 * First slot holding a valid raw FIT (d00dfeed) wins. */
	.kern_slots  = { 0x01700000UL, 0x04700000UL, 0x07700000UL },
	.kern_slot_size = { 0x03000000UL, 0x03000000UL, 0x00800000UL },
	.nr_kern_slots = 3,
};

/* Template for a third-party-manufactured ZTE device (NO env block):
 * copy this, fill fit_phys/fit_max_size, keep has_env_block = 0. */
#if defined(BOARD_GENERIC)
static const struct loader_board board_generic = {
	.name        = "Generic ZTE third-party (no env block)",
	.fit_phys    = 0x00000000UL,
	.fit_max_size= 0x01f00000UL,
	.has_env_block = 0,
};
#endif

const struct loader_board *board_get(void)
{
#if defined(BOARD_GENERIC)
	return &board_generic;
#else
	return &board_g7615_oem;
#endif
}
