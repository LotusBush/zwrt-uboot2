/* SPDX-License-Identifier: GPL-2.0+ */
/*
 * ZX279132 (G7615) DRAM windows.
 *
 * ipsec / se_ddr / woe / secmon come from the ZWRT zx279132.dtsi.
 * The BMU / hash / IDM NPPT DMA windows below are provisional bring-up
 * values (after WOE, below the normal RAM gap); re-check them when the
 * G7615 NPPT port is enabled.
 */
#ifndef __G7615_NPPT_LAYOUT_H
#define __G7615_NPPT_LAYOUT_H

#define G7615_IPSEC_BASE  0x8f800000
#define G7615_IPSEC_SIZE  0x00200000

#define G7615_SEDDR_BASE  0x91000000
#define G7615_SEDDR_SIZE  0x02000000

#define G7615_WOE_BASE    0x93000000
#define G7615_WOE_SIZE    0x02000000

#define G7615_BMU_BASE    0x95000000
#define G7615_BMU_SIZE    0x01400000

#define G7615_HASH_BASE   0x96400000
#define G7615_HASH_SIZE   0x01000000

#define G7615_IDM_BASE    0x97400000
#define G7615_IDM_SIZE    0x00a00000
#define G7615_DMA_END     (G7615_IDM_BASE + G7615_IDM_SIZE)

#define G7615_SECMON_BASE 0x9ef80000
#define G7615_SECMON_SIZE 0x01080000

#endif
