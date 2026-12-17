# SPDX-License-Identifier: GPL-2.0+

obj-y += sg350h.o
obj-$(CONFIG_ZX279133_GE) += ppu-image.o

# Optional local input. Keep the vendor binary outside the source tree.
ifneq ($(strip $(SG350H_PPU_FILE)),)
AFLAGS_ppu-image.o += -DSG350H_PPU_FILE=\"$(abspath $(SG350H_PPU_FILE))\"
$(obj)/ppu-image.o: $(abspath $(SG350H_PPU_FILE))
endif
