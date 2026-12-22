/* SPDX-License-Identifier: GPL-2.0+ */
	.section .rodata.sg350h_ppu, "a"
	.balign 8
	.global sg350h_ppu_start, sg350h_ppu_end
sg350h_ppu_start:
	.incbin "/home/work/zx21973x/Project/openwrt/ZWRT-mainline/package/firmware/zte/flies/zx279133-npu.bin"
sg350h_ppu_end:
