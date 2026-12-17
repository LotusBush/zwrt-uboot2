// SPDX-License-Identifier: GPL-2.0+
#include <config.h>
#include <linux/kernel.h>
#include "desc.h"

static const struct rtk_board_desc sg350h_desc = {
	.name = "STAR SG350H",
	.version = "2026.12",
	.variant = NULL,
	.reset_pin = 0,		/* gpio0.0, active low */
	.reset_active_low = true,
};

const struct rtk_board_desc *rtk_board_desc(void)
{
	return &sg350h_desc;
}
