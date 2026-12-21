// SPDX-License-Identifier: GPL-2.0+
#include <config.h>
#include <linux/kernel.h>
#include <rtk_board.h>
#ifdef CONFIG_RTK_WEB_FAILSAFE
#include "recovery.h"
#endif

static const struct rtk_boot_layout g7615_boot = {
	.ubi_part = "ubi",
	.firmware_volume = "rootfs",
	.overlay_volume = "rootfs_data",
};

const struct rtk_boot_layout *rtk_boot_layout(void)
{
	return &g7615_boot;
}

#ifdef CONFIG_RTK_WEB_FAILSAFE
static const struct rtk_ubi_volume g7615_volumes[] = {
	{ "rootfs", RTK_VOL_FIRMWARE, 0, true },
	{ "rootfs_data", RTK_VOL_DATA, 0, true },
};

const struct rtk_recovery_layout *rtk_recovery_layout(void)
{
	static const struct rtk_recovery_layout layout = {
		.boot_mtd = "kernel",
		.loader_mtd = "others",
		.nand_dev = "spi-nand0",
		.boot = &g7615_boot,
		.ubi_mtd = 7,
		.flash_size = 0x10000000,
		.volumes = g7615_volumes,
		.nr_volumes = ARRAY_SIZE(g7615_volumes),
	};

	return &layout;
}
#endif
