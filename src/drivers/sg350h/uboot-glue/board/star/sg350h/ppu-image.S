/* SPDX-License-Identifier: GPL-2.0+ */

	.section .rodata.sg350h_ppu, "a"
	.balign 8
	.global sg350h_ppu_start, sg350h_ppu_end
sg350h_ppu_start:
#ifdef SG350H_PPU_FILE
	.incbin SG350H_PPU_FILE
#endif
sg350h_ppu_end:
