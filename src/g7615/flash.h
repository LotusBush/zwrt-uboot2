/* SPDX-License-Identifier: GPL-2.0 */
/* Generic flash write logic: write a byte-exact template blob into a NAND
 * region, filling the remainder with a chosen byte. Reusable for env blocks
 * or any other persistent control blob. */
#ifndef _LOADER_FLASH_H
#define _LOADER_FLASH_H
#include <stdint.h>

/* Write `tmpl` (tmpl_len bytes) at `phys`, fill the rest of `size` with
 * `fill`. Erases the affected blocks first. CRC32, if any, must already be
 * embedded in the template by its producer. Returns 0 on success. */
int flash_write_blob(uint32_t phys, uint32_t size,
                     const uint8_t *tmpl, uint32_t tmpl_len, uint8_t fill);

#endif
