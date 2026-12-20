// SPDX-License-Identifier: GPL-2.0+
/* IDM descriptor ABI for SG350H internal direct GE. */

#include <asm/byteorder.h>
#include <asm/io.h>
#include <linux/build_bug.h>
#include <linux/errno.h>
#include <linux/if_ether.h>
#include <linux/string.h>
#include "zx279132.h"

/* Runtime TX output-port override (0 = use hw_port). Vendor G7615 uses
 * output_port=4 for SMAC2; default 3 keeps current behaviour. */
static int g_tx_outport = 3;
static int g_tx_f23 = 0;
static int g_tx_m4 = -1;  /* -1 = default 0x08000000; 0 = vendor value */
void zx279132_idm_set_tx_outport(int v) { g_tx_outport = v; }
int zx279132_idm_get_tx_outport(void) { return g_tx_outport; }
void zx279132_idm_set_f23(int v) { g_tx_f23 = v; }
int zx279132_idm_get_f23(void) { return g_tx_f23; }
void zx279132_idm_set_m4(int v) { g_tx_m4 = v; }
int zx279132_idm_get_m4(void) { return g_tx_m4; }

#define ZX_IDM_RX_LENGTH	GENMASK(13, 0)
#define ZX_IDM_RX_BAD_FLAGS	(BIT(14) | BIT(15))
#define ZX_IDM_RX_SOURCE_SHIFT	16
#define ZX_IDM_RX_SOURCE_MASK	0x3f

static_assert(sizeof(struct zx279132_idm_desc) == 32);

/* dma is the bus address of bounce. The caller owns cache maintenance and
 * must keep bounce and desc live until the hardware completes the request.
 */
int zx279132_idm_encode_tx(struct zx279132_idm_desc *desc, void *bounce,
			   const void *frame, unsigned int len, u32 dma,
			   unsigned int hw_port)
{
	unsigned int wire_len = len < ETH_ZLEN ? ETH_ZLEN : len;

	if (!dma || (hw_port & ~0xffU))
		return -EINVAL;
	if (len < ETH_HLEN || len > ZX279132_TX_FRAME_MAX)
		return -EMSGSIZE;
	if (wire_len - 1 > U32_MAX - dma)
		return -ERANGE;

	/* ZWRT zx279133-netdev.c start_xmit (multi_port LAN TX) pads with
	 * skb_put_padto(..., ETH_ZLEN) before publishing the descriptor; the
	 * descriptor length and DMA payload therefore both cover wire_len.
	 *   metadata[0]  = IDM_TX_CONTROL | (outport << 16);
	 *   metadata[4]  = 0x08000000 (multi_port) ;
	 * where outport = multi_port_mode ? primary_hw_port : tx_port.  The
	 * caller passes the already-selected outport as hw_port. */
	memcpy(bounce, frame, len);
	memset((u8 *)bounce + len, 0, wire_len - len);
	memset(desc, 0, sizeof(*desc));
	desc->address = cpu_to_le32(dma);
	desc->length_flags = cpu_to_le32((wire_len << 1) |
					 (ZX279132_TX_SELECTOR << 24));
	desc->metadata[0] = cpu_to_le32(ZX279132_IDM_TX_CONTROL |
				       (hw_port << 16));
	desc->metadata[4] = cpu_to_le32(0x08000000);
	return wire_len;
}

/* RX source and length are both in descriptor word 1 (ZWRT 330/406). */
int zx279132_idm_decode_rx(__le32 flags, unsigned int hw_port)
{
	u32 word = le32_to_cpu(flags);
	unsigned int len = word & ZX_IDM_RX_LENGTH;

	/* ZWRT never drops a frame because its source port differs from the
	 * receiving CPU queue: source only selects the destination netdev.
	 * With a single netif all valid frames must be accepted, otherwise
	 * broadcast ARP from the other LAN ports is discarded here. */
	if (word & ZX_IDM_RX_BAD_FLAGS)
		return -EBADMSG;
	if (len < ETH_HLEN || len > ZX279132_TX_FRAME_MAX)
		return -EMSGSIZE;
	return len;
}

u16 zx279132_idm_rx_count(void __iomem *idm, unsigned int queue)
{
	/* Mirrors ZWRT zx279132_idm_rx_count(): the 16-bit count for a queue
	 * is split across two registers 16 bytes apart (banks +49/+53). */
	unsigned int pair = queue >> 1;
	u32 first, second;

	if (queue >= ZX279132_IDM_CPU_RX_QUEUES)
		return 0;
	first = readl(idm + 4 * (pair + 49));
	second = readl(idm + 4 * (pair + 53));
	if (queue & 1)
		return (second & GENMASK(31, 16)) | (first >> 16);
	return (second << 16) | (first & GENMASK(15, 0));
}
