// SPDX-License-Identifier: GPL-2.0-only
/* SG350H IDM register order from ZWRT zx279132_idm_tx_configure(). */

#include <asm/byteorder.h>
#include <asm/io.h>
#include <asm/cache.h>
#include <asm/unaligned.h>
#include <linux/build_bug.h>
#include <linux/errno.h>
#include <linux/iopoll.h>
#include <linux/string.h>
#include <env.h>
#include <vsprintf.h>
#include "zx279132.h"

#define TX_OFF		0
#define RX_OFF		0x020000U
#define BP_OFF		0x1a0000U
#define BP_JUMBO_OFF	0x1a4000U
#define FREE0_OFF	0x1a8000U
#define FREE1_OFF	0x1e8000U
#define FREE2_OFF	0x228000U
#define RX_BUF_OFF	0x268000U
#define RX_HEADROOM	0x40U
#define RX_BUF_SLOT	0x1000U  /* 4K page, matches page_pool */
#define TX_BUF_OFF	(RX_BUF_OFF + ZX279132_IDM_RX_BUFFER_COUNT * RX_BUF_SLOT)
#define USED_SIZE	(TX_BUF_OFF + RX_BUF_SLOT)
#define TX_TIMEOUT_US	100000
#define RX_POLL_BUDGET	32
#define RX_DRAIN_TIMEOUT_US	10000
#define LOCAL_RX_MASK	(GENMASK(11, 8) | GENMASK(7, 4))

static_assert(RX_OFF == ZX279132_IDM_TX_QUEUES * ZX279132_IDM_TX_DEPTH *
	      sizeof(struct zx279132_idm_desc));
static_assert(BP_OFF - RX_OFF == ZX279132_IDM_RX_QUEUES *
	      ZX279132_IDM_RX_RING_SIZE * sizeof(struct zx279132_idm_desc));
static_assert(BP_JUMBO_OFF - BP_OFF == ZX279132_IDM_BP_RING_SIZE * sizeof(u32));

/* Prepare only with the engine owned by this caller and all MACs stopped.
 * The reserved mapping must remain valid until the engine has stopped.
 */
int zx279132_idm_ring_prepare(void __iomem *nppt,
			     struct zx279132_idm_ring *ring)
{
	void __iomem *idm = nppt + ZX279132_IDM_BASE;
	u32 control;
	unsigned int i;
	u8 *cpu;

	if (!ring || !ring->cpu || !ring->dma || (ring->dma & 0xfff) ||
	    ((ulong)ring->cpu & 0xfff) || ring->size < USED_SIZE)
		return -EINVAL;
	if (ring->active)
		return -EBUSY;
	if (USED_SIZE - 1 > U32_MAX - ring->dma ||
	    ring->dma > U32_MAX - ZX279132_IDM_ALIAS_OFFSET)
		return -ERANGE;
	if ((readl(nppt + ZX279132_NP_READY) & ZX279132_NP_READY_MASK) !=
	    ZX279132_NP_READY_MASK)
		return -EIO;

	cpu = ring->cpu;
	/* Real ZX279132 driver (immortalwrt-wen) has no dma-ranges on the
	 * ethernet node: IDM/DMA addresses are plain physical.  ZWRT-133 mcode
	 * needed the +0x20000000 alias.  Default plain physical for native PPU;
	 * env idmalias=1 restores the legacy alias.
	 */
	ring->dma_alias = ring->dma;
	if (env_get("idmalias") && simple_strtoul(env_get("idmalias"), NULL, 0))
		ring->dma_alias = ring->dma + ZX279132_IDM_ALIAS_OFFSET;
	memset(cpu, 0, RX_BUF_OFF);
	/* immortalwrt-wen: BP ring holds the PAGE START physical address;
	 * the IDM_RX_HEADROOM register tells HW to place the frame at +0x40.
	 * Descriptor buf_pa therefore equals the page start, not page+headroom. */
	for (i = 0; i < ZX279132_IDM_RX_BUFFER_COUNT; i++)
		put_unaligned_be32(ring->dma_alias + RX_BUF_OFF + i * RX_BUF_SLOT,
				   cpu + BP_OFF + i * sizeof(u32));
	/* The hardware reads the buffer pool from DDR; push our writes out. */
	flush_dcache_range((unsigned long)(cpu + BP_OFF),
		ALIGN((unsigned long)(cpu + BP_OFF) +
		      ZX279132_IDM_RX_BUFFER_COUNT * sizeof(u32),
		      ARCH_DMA_MINALIGN));
	/* Same for the zeroed RX descriptor rings: a dirty zero line evicted
	 * later would wipe descriptors the engine has written meanwhile.
	 */
	flush_dcache_range((unsigned long)(cpu + RX_OFF),
		ALIGN((unsigned long)(cpu + RX_OFF) +
		      ZX279132_IDM_RX_QUEUES * ZX279132_IDM_RX_RING_SIZE *
		      sizeof(struct zx279132_idm_desc), ARCH_DMA_MINALIGN));
	wmb();

	control = readl(idm);
	/* Native ZX279132 (immortalwrt-wen): IDM_CTRL selects descriptor->KEY
	 * extraction; the native PPU reads outport from KEY[0x028]. */
	control = (control & 0x800fffffU) | 0x01ff0007U;
	writel(control, idm);
	writel(0x06060606, idm + 0x0054);
	writel(0x00060606, idm + 0x0058);
	writel(0x07070707, idm + 0x005c);
	writel(0x07070707, idm + 0x0060);
	/* 0x05c0 is ZX279133-only. */
	writel(20, idm + 0x0090);
	writel(1, idm + 0x0094);
	writel(0x00000f49, idm + 0x03fc);
	writel(0, idm + 0x00bc);
	writel((readl(idm + 0x02c8) & 0xc0ffffffU) | 0x12000000U, idm + 0x02c8);
	writel(0x00000210, idm + 0x0074);
	for (i = 0x14; i <= 0x34; i += 4)
		writel(0x00800080, idm + i);
	writel(0x0000c350, idm + 0x0038);
	writel(0x00000080, idm + 0x0010);

	/* immortalwrt-wen idm_init(): headroom 0x40, 0x10c/0x110 = 0x100. */
	writel(RX_HEADROOM, idm + 0x0124);
	writel(0x00000100, idm + 0x010c);
	writel(0x00000100, idm + 0x0110);
	writel(ring->dma_alias + BP_OFF, idm + 0x0104);
	writel(ring->dma_alias + BP_JUMBO_OFF, idm + 0x0108);
	writel(ring->dma_alias + FREE0_OFF, idm + 0x0118);
	writel(ring->dma_alias + FREE1_OFF, idm + 0x011c);
	/* NORMAL_FREE_RING4 (0x0408) is ZX279133-only. */
	writel(0, idm + 0x00c0);
	/* Native driver keeps IDM_CTRL bit28 clear and latches rings via
	 * IDM_RING_CFG = 0x04000000 (not ZWRT's CTRL bit28). */
	writel(readl(idm) & 0x8fffffffU, idm);
	writel(0x000003e8, idm + 0x0070);
	writel(ring->dma_alias + RX_OFF, idm + 0x0008);
	writel(0x04000000U, idm + 0x000c);
	/* Native ZX279132: IDM_INT_ROUTE_CPU (0x44) = all queues to CPU;
	 * no ZWRT-133 LOCAL_RX_MASK exclusion (native PPU CPU RX uses qid 0x193). */
	writel(0xffffffffU, idm + 0x0040);
	writel(0x00ffffffU, idm + 0x0044);
	writel(0, idm + 0x0048);
	writel(0, idm + 0x004c);
	writel(0, idm + 0x0050);
	/* 0x006c is ZX279133-only. */
	writel(ring->dma_alias + TX_OFF, idm + ZX279132_IDM_TX_BASE);
	ring->regs = idm;
	memset(ring->rx_cons, 0, sizeof(ring->rx_cons));
	ring->bp_prod = ZX279132_IDM_RX_BUFFER_COUNT;
	ring->poll_queue = 0;
	ring->held = NULL;
	ring->faulted = false;
	ring->paused = true;
	ring->tx_pending = false;
	ring->tx_done = readl(idm + zx279132_idm_tx_done(ZX279132_CPU_TX_QUEUE));
	/* immortalwrt-wen idm_init(): BP_ADD (0x100) is filled in chunks of
	 * 0x3ff; normal pages added, jumbo count 0 (no jumbo pool in U-Boot). */
	{
		u32 rem = ZX279132_IDM_RX_BUFFER_COUNT;
		while (rem) {
			u32 nc = rem > 0x3ffU ? 0x3ffU : rem;
			writel(nc, idm + ZX279132_IDM_BP_REFILL);
			rem -= nc;
		}
	}
	ring->active = true;
	return 0;
}

int zx279132_idm_send(struct zx279132_idm_ring *ring, const void *frame,
		      unsigned int len, unsigned int hw_port)
{
	const unsigned int queue = ZX279132_CPU_TX_QUEUE;
	struct zx279132_idm_desc *tx = ring->cpu;
	u16 expected = ring->tx_done + 1;
	u32 status;
	unsigned int slot;
	int ret;

	if (!ring->active || ring->paused || ring->faulted)
		return -ENETDOWN;
	if (ring->tx_pending)
		return -EBUSY;
	slot = queue * ZX279132_IDM_TX_DEPTH +
	       (ring->tx_done & (ZX279132_IDM_TX_DEPTH - 1));
	ret = zx279132_idm_encode_tx(&tx[slot], (u8 *)ring->cpu + TX_BUF_OFF,
				     frame, len, ring->dma_alias + TX_BUF_OFF, hw_port);
	if (ret < 0)
		return ret;
	{
		const u8 *f = frame;
		printf("[TXD] dst=%02x:%02x:%02x:%02x:%02x:%02x len=%u lf=%08x m0=%08x m4=%08x\n",
		       f[0], f[1], f[2], f[3], f[4], f[5], len,
		       le32_to_cpu(tx[slot].length_flags),
		       le32_to_cpu(tx[slot].metadata[0]),
		       le32_to_cpu(tx[slot].metadata[4]));
	}

	/* Push descriptor and frame payload out to DDR before ringing the
	 * doorbell; otherwise the engine DMA-reads stale (zero) cachelines. */
	flush_dcache_range((unsigned long)&tx[slot],
		ALIGN((unsigned long)&tx[slot] + sizeof(*tx), ARCH_DMA_MINALIGN));
	flush_dcache_range((unsigned long)((u8 *)ring->cpu + TX_BUF_OFF),
		ALIGN((unsigned long)((u8 *)ring->cpu + TX_BUF_OFF) + len,
		      ARCH_DMA_MINALIGN));
	ring->tx_pending = true;
	wmb();
	writel(BIT(ZX279132_IDM_TX_DOORBELL_SHIFT),
	       ring->regs + zx279132_idm_tx_doorbell(queue));
	ret = readl_poll_sleep_timeout(ring->regs + zx279132_idm_tx_done(queue),
				      status, (u16)status == expected,
				      1, TX_TIMEOUT_US);
	if (ret) {
		/* The outstanding descriptor still owns the bounce buffer. */
		return ret;
	}
	ring->tx_done = expected;
	ring->tx_pending = false;
	return 0;
}

static void idm_return_rx(struct zx279132_idm_ring *ring,
			  struct zx279132_idm_desc *desc, unsigned int queue,
			  u32 dma)
{
	u8 *bp = (u8 *)ring->cpu + BP_OFF;

	put_unaligned_be32(dma, bp + ring->bp_prod * sizeof(u32));
	flush_dcache_range((unsigned long)(bp + ring->bp_prod * sizeof(u32)),
		ALIGN((unsigned long)(bp + ring->bp_prod * sizeof(u32)) +
		      sizeof(u32), ARCH_DMA_MINALIGN));
	ring->bp_prod = (ring->bp_prod + 1) & (ZX279132_IDM_BP_RING_SIZE - 1);
	ring->rx_cons[queue] = (ring->rx_cons[queue] + 1) &
			      (ZX279132_IDM_RX_RING_SIZE - 1);
	/* Do not write the RX descriptor back: four 32-byte descriptors share
	 * one 64-byte cache line, and a write-back would overwrite the
	 * neighbouring descriptors the hardware has already filled.
	 */
	wmb();
	writel(1 | (queue << 12), ring->regs + ZX279132_IDM_RX_RELEASE);
	writel(1, ring->regs + ZX279132_IDM_BP_REFILL);
}

static int idm_poll_rx(struct zx279132_idm_ring *ring, unsigned int hw_port,
		       u8 **packet)
{
	struct zx279132_idm_desc *rx = (void *)((u8 *)ring->cpu + RX_OFF);
	unsigned int tries;

	if (!ring->active || ring->faulted)
		return -ENETDOWN;
	if (ring->held)
		return -EBUSY;

	for (tries = 0; tries < RX_POLL_BUDGET; tries++) {
		unsigned int queue = ring->poll_queue;
		struct zx279132_idm_desc *desc;
		u32 dma, offset;
		int len;

		ring->poll_queue = (queue + 1) % ZX279132_IDM_CPU_RX_QUEUES;
		if (!zx279132_idm_rx_count(ring->regs, queue))
			continue;
		desc = rx + queue * ZX279132_IDM_RX_RING_SIZE + ring->rx_cons[queue];
		/* Hardware DMA-wrote this descriptor; drop any stale cacheline. */
		invalidate_dcache_range((unsigned long)desc,
			ALIGN((unsigned long)desc + sizeof(*desc), ARCH_DMA_MINALIGN));
		dma = le32_to_cpu(READ_ONCE(desc->address));
		if (!dma)
			continue;
		rmb();
		offset = dma - (ring->dma_alias + RX_BUF_OFF);
		if (dma < ring->dma_alias + RX_BUF_OFF || offset % RX_BUF_SLOT ||
		    offset / RX_BUF_SLOT >= ZX279132_IDM_RX_BUFFER_COUNT) {
			/* Do not dereference or repost an address outside this pool. */
			ring->faulted = true;
			return -EIO;
		}
		len = packet ? zx279132_idm_decode_rx(READ_ONCE(desc->length_flags),
						   hw_port) : -ENOMSG;
		if (len < 0) {
			idm_return_rx(ring, desc, queue, dma);
			continue;
		}
		ring->held = desc;
		ring->held_dma = dma;
		ring->held_queue = queue;
		ring->held_len = len;
		*packet = (u8 *)ring->cpu + (dma - ring->dma_alias) + RX_HEADROOM;
		invalidate_dcache_range((unsigned long)*packet,
			ALIGN((unsigned long)*packet + len, ARCH_DMA_MINALIGN));
		return len;
	}
	return -EAGAIN;
}

int zx279132_idm_recv(struct zx279132_idm_ring *ring, unsigned int hw_port,
		      u8 **packet)
{
	if (ring->paused)
		return -ENETDOWN;
	return idm_poll_rx(ring, hw_port, packet);
}

int zx279132_idm_free_pkt(struct zx279132_idm_ring *ring, const u8 *packet,
			  unsigned int len)
{
	if (!ring->active || !ring->held || len != ring->held_len ||
	    packet != (u8 *)ring->cpu + (ring->held_dma - ring->dma_alias) + RX_HEADROOM)
		return -EINVAL;

	idm_return_rx(ring, ring->held, ring->held_queue, ring->held_dma);
	ring->held = NULL;
	return 0;
}

/* The caller disables MAC admission before pausing. A receive callback may
 * still hold a packet, so leave its descriptor available to free_pkt().
 */
void zx279132_idm_pause(struct zx279132_idm_ring *ring)
{
	ring->paused = true;
}

/* Resume with every MAC still disabled. Keep the rings programmed across
 * commands so the hardware producer and software consumer stay in sync.
 */
int zx279132_idm_resume(struct zx279132_idm_ring *ring)
{
	unsigned long start;
	unsigned int queue;
	u32 status;
	int ret;

	if (!ring->active || ring->faulted)
		return -ENETDOWN;
	if (ring->held)
		return -EBUSY;
	if (ring->tx_pending) {
		u16 expected = ring->tx_done + 1;

		ret = readl_poll_sleep_timeout(ring->regs +
					      zx279132_idm_tx_done(ZX279132_CPU_TX_QUEUE),
					      status, (u16)status == expected,
					      1, TX_TIMEOUT_US);
		if (ret)
			return ret;
		ring->tx_done = expected;
		ring->tx_pending = false;
	}

	start = timer_get_us();
	do {
		ret = idm_poll_rx(ring, 0, NULL);
		if (ret != -EAGAIN)
			return ret;
		for (queue = 0; queue < ZX279132_IDM_CPU_RX_QUEUES; queue++)
			if (zx279132_idm_rx_count(ring->regs, queue))
				break;
		if (queue == ZX279132_IDM_CPU_RX_QUEUES) {
			ring->paused = false;
			return 0;
		}
		udelay(1);
	} while (timer_get_us() - start < RX_DRAIN_TIMEOUT_US);

	return -ETIMEDOUT;
}
