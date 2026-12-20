/* SPDX-License-Identifier: GPL-2.0+ */

	.section .rodata.g7615_ppu, "a"
	.balign 8
	.global g7615_ppu_start, g7615_ppu_end
g7615_ppu_start:
#ifdef G7615_PPU_FILE
	.incbin G7615_PPU_FILE
#endif
g7615_ppu_end:
