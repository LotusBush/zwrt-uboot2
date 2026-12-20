# SPDX-License-Identifier: GPL-2.0+

obj-y += g7615.o
obj-$(CONFIG_SYSRESET) += zx_reset.o
obj-$(CONFIG_ARMV8_PSCI) += psci.o
obj-$(CONFIG_ZX279132_GE) += ppu-image.o
obj-$(CONFIG_RTK_WEB_FAILSAFE) += boot_menu.o failsafe/

# Optional local input. Keep the vendor binary outside the source tree.
ifneq ($(strip $(G7615_PPU_FILE)),)
AFLAGS_ppu-image.o += -DG7615_PPU_FILE=\"$(abspath $(G7615_PPU_FILE))\"
$(obj)/ppu-image.o: $(abspath $(G7615_PPU_FILE))
endif
