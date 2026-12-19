# SPDX-License-Identifier: GPL-2.0+

obj-y += sg350h.o
obj-$(CONFIG_SYSRESET) += zx_reset.o
obj-$(CONFIG_ARMV8_PSCI) += psci.o
obj-$(CONFIG_ZX279133_GE) += ppu-image.o
obj-$(CONFIG_RTK_WEB_FAILSAFE) += boot_menu.o failsafe/
obj-$(CONFIG_RTK_WEB_FAILSAFE) += irqtest.o

# Optional local input. Keep the vendor binary outside the source tree.
ifneq ($(strip $(SG350H_PPU_FILE)),)
AFLAGS_ppu-image.o += -DSG350H_PPU_FILE=\"$(abspath $(SG350H_PPU_FILE))\"
$(obj)/ppu-image.o: $(abspath $(SG350H_PPU_FILE))
endif
