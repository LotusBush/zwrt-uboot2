// SPDX-License-Identifier: GPL-2.0+
#include <config.h>
#include <linux/kernel.h>
#include <rtk_board.h>
#ifdef CONFIG_RTK_WEB_FAILSAFE
#include "recovery.h"
#endif

static const struct rtk_boot_layout sg350h_boot = {
	.ubi_part = "ubi",
	.firmware_volume = "rootfs",
	.overlay_volume = "rootfs_data",
};

const struct rtk_boot_layout *rtk_boot_layout(void)
{
	return &sg350h_boot;
}

#ifdef CONFIG_RTK_WEB_FAILSAFE
static const struct rtk_ubi_volume sg350h_volumes[] = {
	{ "rootfs", RTK_VOL_FIRMWARE, 0, true },
	{ "rootfs_data", RTK_VOL_DATA, 0, true },
};

const struct rtk_recovery_layout *rtk_recovery_layout(void)
{
	static const struct rtk_recovery_layout layout = {
		.boot_mtd = "kernel1",
		.loader_mtd = "loader",
		.nand_dev = "nand0",
		.boot = &sg350h_boot,
		.ubi_mtd = 7,
		.flash_size = 0x10000000,
		.volumes = sg350h_volumes,
		.nr_volumes = ARRAY_SIZE(sg350h_volumes),
	};

	return &layout;
}
#endif
