/* SPDX-License-Identifier: GPL-2.0 */
/* Board abstraction: everything that differs per device lives here.
 * The framework core (start.S/hw.c/fit.c/net.c/menu) must not hardcode any
 * board-specific address, key, LED, or control mechanism. */
#ifndef _LOADER_BOARD_H
#define _LOADER_BOARD_H
#include <stdint.h>

struct loader_board {
	const char *name;

	/* FIT image location (raw 64-bit FIT in a flash partition) */
	uint32_t fit_phys;        /* physical flash offset of kernel FIT */
	uint32_t fit_max_size;    /* max FIT bytes to read */
	uint32_t fit_hdr_off;     /* ZTE slot header bytes before FIT (0 or 0x1e0) */

	/* Optional env-block control mechanism.
	 * ONLY ZTE- manufactured encrypted-boot devices (e.g. G7615 OEM)
	 * have this plaintext env block that the stock encrypted U-Boot reads.
	 * Third-party-manufactured ZTE devices have NO such block -> set
	 * has_env_block = 0 and the framework skips it entirely. */
	int      has_env_block;
	uint32_t env_phys;        /* e.g. 0x280000 */
	uint32_t env_size;        /* e.g. 0x20000  */
	const uint8_t *env_template;
	uint32_t env_template_len;/* e.g. 809 (CRC32 already embedded) */

	/* Flash geometry + loader slot */
	uint32_t flash_size;      /* total NAND bytes */
	uint32_t loader_phys;     /* U-Boot loader slot offset */
	uint32_t loader_max;      /* loader slot max bytes */
	int      loader_zte_slot; /* 1 = ZTE slot image (0x1e0 hdr + FIT), 0 = uImage */
	int      loader_env_boot; /* 1 = env bootcmd loads loader from others (mt7) */

	/* Candidate kernel slots (raw FIT). Boot probes these in order and
	 * boots from the first one that holds a valid FIT (d00dfeed). */
	uint32_t kern_slots[2];
	uint32_t kern_slot_size[2];
	int      nr_kern_slots;
};

/* Active board, selected at build time via -DBOARD_xxx */
const struct loader_board *board_get(void);


#endif
