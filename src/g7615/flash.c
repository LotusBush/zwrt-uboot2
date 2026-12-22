/* SPDX-License-Identifier: GPL-2.0 */
#include "hw.h"
#include "flash.h"

int flash_write_blob(uint32_t phys, uint32_t size,
                     const uint8_t *tmpl, uint32_t tmpl_len, uint8_t fill)
{
	static uint8_t blk[NAND_PAGE_SIZE];
	uint32_t blkno = phys / NAND_BLOCK_SIZE;
	uint32_t nblk = (size + NAND_BLOCK_SIZE - 1) / NAND_BLOCK_SIZE;
	uint32_t b, p;
	int ret;

	if (phys % NAND_BLOCK_SIZE || tmpl_len > size)
		return -1;

	/* Erase all affected blocks */
	for (b = 0; b < nblk; b++) {
		ret = nand_erase_block(blkno + b);
		if (ret) { bprintf("[FLASH] erase blk=%u ret=%d\n", blkno + b, ret); return ret; }
	}

	/* Write each page: template bytes then fill */
	for (p = 0; p < size / NAND_PAGE_SIZE; p++) {
		uint32_t off = p * NAND_PAGE_SIZE;
		bw_memset(blk, fill, NAND_PAGE_SIZE);
		if (off < tmpl_len) {
			uint32_t n = NAND_PAGE_SIZE;
			if (n > tmpl_len - off) n = tmpl_len - off;
			bw_memcpy(blk, tmpl + off, n);
		}
		ret = nand_write_page(blkno + p / NAND_PAGES_PER_BLK,
		                      p % NAND_PAGES_PER_BLK, blk);
		if (ret) { bprintf("[FLASH] write p=%u ret=%d\n", p, ret); return ret; }
	}
	return 0;
}
