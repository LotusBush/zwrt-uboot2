/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef __ZX279132_UBOOT_H
#define __ZX279132_UBOOT_H

#include <linux/bitops.h>
#include <linux/types.h>

/* Values taken from ZWRT patches 320/330/340/405/406. */

/* ZX279132 SE SMMU0 internal SRAM layout (4-bank QMG = 0x0f):
 * QMG owns [12288, 20480); ERAM starts at 4096..12287 and continues at
 * 20480..36863; PLCR mode-3 base = 45056 (0xb000).
 */
#define ZX279132_SMMU0_ERAM_START_BLOCK	4096U
#define ZX279132_SMMU0_QMG_SKIP_START	12288U
#define ZX279132_SMMU0_QMG_SKIP_END	20480U
#define ZX279132_SMMU0_PRE_QMG_SHIFT	8192U
#define ZX279132_SMMU0_POST_QMG_SHIFT	3310U

static inline u32 zx279132_eram_pre_qmg_block(u32 blk)
{
	return blk - ZX279132_SMMU0_PRE_QMG_SHIFT;
}

static inline u32 zx279132_eram_post_qmg_block(u32 blk)
{
	return blk + ZX279132_SMMU0_POST_QMG_SHIFT;
}

static inline u32 zx279132_smmu0_eram_alloc(u32 *cursor, u32 depth)
{
	u32 base = *cursor;

	if (base < ZX279132_SMMU0_QMG_SKIP_END &&
	    base + depth > ZX279132_SMMU0_QMG_SKIP_START)
		base = ZX279132_SMMU0_QMG_SKIP_END;
	*cursor = base + depth;
	return base;
}

#define ZX279132_QMG_RAM_MASK		GENMASK(3, 0)
#define ZX279132_RED_ALL_SHARE_MAX	0x20050
#define ZX279132_RED_CW_IN_SHARE_MAX	0x20068
#define ZX279132_RED_CFG_MASK		GENMASK(4, 0)
#define ZX279132_RED_CFG_VALUE		0x16U
#define ZX279132_PPU_OEM_TAIL_START	16304U
#define ZX279132_PPU_SE_TRAMP_PC	6864U
#define ZX279132_PPU_SE_TRAMP_MAX	8U

#define ZX279132_NPPT_BASE              0x19000000UL
#define ZX279132_IDM_BASE               0x280000UL
#define ZX279132_NP_READY               0x0080
#define ZX279132_NP_READY_MASK          0x01fd
#define ZX279132_IDM_TX_BASE            0x0004
#define ZX279132_IDM_RX_RELEASE         0x0088
#define ZX279132_IDM_BP_REFILL          0x0100
#define ZX279132_IDM_TX_DEPTH           1024U
#define ZX279132_IDM_TX_QUEUES          4U
#define ZX279132_IDM_CPU_TX_FIRST       1U
#define ZX279132_IDM_RX_QUEUES          24U
#define ZX279132_IDM_RX_RING_SIZE       2048U
#define ZX279132_IDM_CPU_RX_QUEUES     ZX279132_IDM_RX_QUEUES
#define ZX279132_IDM_BP_RING_SIZE       4096U
#define ZX279132_IDM_RX_BUFFER_COUNT    2048U
#define ZX279132_IDM_RX_BUFFER_STRIDE   0x940U
#define ZX279132_IDM_TX_DOORBELL_SHIFT  17
#define ZX279132_IDM_TX_CONTROL         0x00400000U
#define ZX279132_TX_SELECTOR            0x0fU
/* ZX279132 LAN reference uses IDM CPU TX ring 0: doorbell 0x080,
 * completion 0x084. ZX279133's CPU_TX_FIRST=1 queue map does not apply.
 */
#define ZX279132_CPU_TX_QUEUE           0U
#define ZX279132_TX_FRAME_MIN           60U
#define ZX279132_TX_FRAME_MAX           1518U
#define ZX279132_SMAC_BASE(i)           (0x40000UL * ((i) + 1U))
#define ZX279132_SMAC_RESET_BIT(i)      BIT(i)
#define ZX279132_SMAC_SOPC_READY(i)     (0x34294UL + 4UL * (i))
#define ZX279132_SMAC_SOPC_SEND_ENABLE(i) (0x342b0UL + 4UL * (i))
#define ZX279132_GEPHY_REFCLK_REG       0x200018UL
#define ZX279132_GEPHY_REFCLK_25M       BIT(12)
#define ZX279132_SYS_SOFT_RESET         0x2c0004UL

struct zx279132_port_profile {
	u8 port_idx;
	u8 smac_idx;
	u8 hw_port;
	u8 phy_addr;
};

/* ZX279132 IDM descriptor byte ABI from immortalwrt-wen zx279132_eth.h. */
struct zx279132_idm_desc {
	__le32 buf_pa;		/* +0 */
	__le16 len_type;	/* +4: ((pkt_len & 0x3fff) << 1) */
	u8 offset;		/* +6 */
	u8 inport_flags;	/* +7: 0x0f */
	u8 omci_l3;		/* +8 */
	u8 l4_offset;		/* +9 */
	u8 outport_ctrl;	/* +10: 0x40 | np_port */
	u8 rsvd0[9];		/* +11..19 */
	__le32 omci_ctrl;	/* +20 */
	__le16 pon_gem_id;	/* +24 */
	__le16 pon_tcont_qid;	/* +26 */
	u8 rsvd1[4];		/* +28..31 */
} __packed;

struct zx279132_idm_rx_desc {
	__le32 buf_pa;
	__le16 len_flags;
	u8 sport_flags;
	u8 out_flags;
	u8 extra[24];
} __packed;

static inline ulong zx279132_idm_tx_doorbell(unsigned int queue)
{
	return queue ? 4UL * (queue + 39U) : 0x80UL;
}

static inline ulong zx279132_idm_tx_done(unsigned int queue)
{
	return queue ? 4UL * (queue + 42U) : 0x84UL;
}

void zx279132_idm_set_tx_outport(int v);
void zx279132_idm_set_f23(int v);
void zx279132_idm_set_m4(int v);
int zx279132_idm_get_m4(void);
int zx279132_idm_get_f23(void);
int zx279132_idm_get_tx_outport(void);
int zx279132_idm_encode_tx(struct zx279132_idm_desc *desc, void *bounce,
			   const void *frame, unsigned int len, u32 dma,
			   unsigned int hw_port);
int zx279132_idm_decode_rx(__le32 flags, unsigned int hw_port);
u16 zx279132_idm_rx_count(void __iomem *idm, unsigned int queue);

int zx279132_smac_link_up(void __iomem *nppt, unsigned int index,
			 int speed, int duplex);
void zx279132_smac_link_down(void __iomem *nppt, unsigned int index);

struct zx279132_nppt_clocks {
	u32 mux;
	u32 gates;
	u32 uni_serdes_gate;
	u32 cci[2];
};

void zx279132_nppt_clocks_enable(void __iomem *topcrm, void __iomem *cci,
				struct zx279132_nppt_clocks *saved);
void zx279132_nppt_clocks_restore(void __iomem *topcrm, void __iomem *cci,
				 const struct zx279132_nppt_clocks *saved);

int zx279132_direct_wan_route(void __iomem *nppt, void __iomem *pps,
			      unsigned int port);
int zx279132_direct_lan_route(void __iomem *nppt, void __iomem *pps,
			     unsigned int port);

int zx279132_spa_access(void __iomem *nppt, u32 mem, u32 word, u32 *value,
			bool read);
int zx279132_ppu_load_native(void __iomem *nppt, void __iomem *pps,
			     const u8 *image, size_t size);
int zx279132_ppu_read_block(void __iomem *pps, u32 pc, u64 inst[4]);

struct zx279132_lan_tm {
	u32 usch_saved[7];
	u32 usch_mount_saved[40];
	u32 uopc_saved[15];
	bool usch_prepared;
	bool uopc_prepared;
};

int zx279132_lan_tm_prepare(void __iomem *base, struct zx279132_lan_tm *state);
void zx279132_lan_tm_restore(void __iomem *base, struct zx279132_lan_tm *state);
int zx279132_uopc_apply_no_wan(void __iomem *base, struct zx279132_lan_tm *state);
int zx279132_lan_global_route(void __iomem *nppt, void __iomem *pps,
			      struct zx279132_lan_tm *state);

struct zx279132_ppu_tables {
	u32 me[16];
	u32 pkt_type;
	bool prepared;
};

int zx279132_ppu_tables_prepare(void __iomem *pps, const u8 *mac,
			       struct zx279132_ppu_tables *state);
void zx279132_ppu_tables_restore(void __iomem *pps,
				 struct zx279132_ppu_tables *state);

struct zx279132_np_runtime {
	u32 nppu_early_saved[5];
	u32 nppu_late_saved[2];
	u32 smct_saved[18];
	u32 sdet_saved[2];
	u32 sipc_saved;
	bool nppu_early_prepared;
	bool nppu_late_prepared;
	bool smct_prepared;
	bool sdet_prepared;
	bool sipc_prepared;
};

int zx279132_np_runtime_prepare(void __iomem *base,
				struct zx279132_np_runtime *state, u32 bmu_count);
void zx279132_np_runtime_restore(void __iomem *base,
				 struct zx279132_np_runtime *state);

int zx279132_mf_prepare(void __iomem *nppt, void __iomem *pps);
int zx279132_se_plcr_prepare(void __iomem *pps);

int zx279132_smmu0_write(void __iomem *pps, u32 addr, const u32 *data,
			 unsigned int words, u32 cmd);
int zx279132_se_tables_prepare(void __iomem *pps);
void zx279132_se_stat_runtime_prepare(void __iomem *pps);

struct zx279132_spa_state {
	u32 tpid[4];
	u32 trap_ethtype[3];
	u32 onu_mac[32];
	u32 trap_mac[8];
	u32 crc_mode;
	bool prepared;
};

int zx279132_spa_prepare(void __iomem *nppt, const u8 *mac,
			 struct zx279132_spa_state *state);
void zx279132_spa_restore(void __iomem *nppt, struct zx279132_spa_state *state);

/* The caller reserves the whole region until the engine has stopped and
 * provides a mapping without dirty aliases for the hardware-owned buffers.
 */
struct zx279132_dma_window {
	void *cpu;
	phys_addr_t phys;
	size_t size;
	void (*publish)(void *cpu, size_t size);
};

struct zx279132_tm_core {
	u32 sipc_saved[2];
	u32 greg_saved[10];
	u32 dma_saved[5];
	u32 bmu_saved[18];
	u32 qmg_saved[7];
	u32 sopc_saved[2];
	u32 red_saved[13];
	u32 red_132_saved[2];
	u32 red_np1_saved[18];
	u32 ssch_saved[8];
	u32 wsch_saved[15];
	u32 woe_sch_saved[2];
	bool ssch_prepared;
	bool wsch_prepared;
	bool woe_sch_prepared;
	bool sopc_prepared;
	bool red_prepared;
	bool bmu_prepared;
	bool qmg_prepared;
	bool np_reset_prepared;
	bool greg_prepared;
	bool dma_prepared;
};

int zx279132_tm_core_prepare(void __iomem *base, struct zx279132_tm_core *state,
			     const struct zx279132_dma_window *region);
void zx279132_tm_core_restore(void __iomem *base, struct zx279132_tm_core *state);

struct zx279132_se_frontend {
	u32 hash_base[8];
	u32 parser_debug;
	u32 crc;
	u32 bulk;
	u32 depth[2];
	bool prepared;
};

int zx279132_se_frontend_prepare(void __iomem *pps,
				 struct zx279132_se_frontend *state,
				 const struct zx279132_dma_window *hash);
void zx279132_se_frontend_restore(void __iomem *pps,
				 struct zx279132_se_frontend *state);

struct zx279132_seddr {
	u32 depth;
	bool prepared;
};

int zx279132_seddr_prepare(void __iomem *pps, struct zx279132_seddr *state,
			  const struct zx279132_dma_window *window);
void zx279132_seddr_restore(void __iomem *pps, struct zx279132_seddr *state);

struct zx279132_nppt_config {
	void __iomem *base;
	void __iomem *pps;
	void __iomem *topcrm;
	void __iomem *cci;
	struct zx279132_dma_window bmu;
	struct zx279132_dma_window hash;
	struct zx279132_dma_window seddr;
	const u8 *mcode;
	size_t mcode_size;
};

struct zx279132_nppt_state {
	struct zx279132_nppt_clocks clocks;
	struct zx279132_tm_core tm;
	struct zx279132_lan_tm lan_tm;
	struct zx279132_se_frontend frontend;
	struct zx279132_seddr seddr;
	struct zx279132_ppu_tables tables;
	struct zx279132_spa_state spa;
	struct zx279132_np_runtime runtime;
	u32 route_clock;
	u32 phy_refclk;
	bool clocked;
	bool port_clocks_set;
};

int zx279132_nppt_prepare(const struct zx279132_nppt_config *cfg,
			 struct zx279132_nppt_state *state, const u8 *mac,
			 const char **failed_stage);
void zx279132_nppt_restore(const struct zx279132_nppt_config *cfg,
			   struct zx279132_nppt_state *state);

/* The NPPT hardware views IDM ring/buffer addresses through a 0x20000000
 * alias window (CPU physical 0x9xxxxxxx -> hardware 0xbxxxxxxx), as proven by
 * the ZWRT dma-ranges, the vendor IDM readback and the validated port.  Keep
 * dma as the CPU/identity base and dma_alias as the value written to IDM
 * registers and descriptors.
 */
#define ZX279132_IDM_ALIAS_OFFSET	0x20000000UL

struct zx279132_idm_ring {
	void *cpu;
	u32 dma;		/* CPU/identity base for pointer arithmetic */
	u32 dma_alias;		/* hardware view: dma + ZX279132_IDM_ALIAS_OFFSET */
	size_t size;
	void __iomem *regs;
	struct zx279132_idm_rx_desc *held;
	u32 held_dma;
	u16 rx_cons[ZX279132_IDM_CPU_RX_QUEUES];
	u16 bp_prod;
	u16 tx_done;
	u16 held_len;
	u8 held_queue;
	u8 poll_queue;
	bool active;
	bool faulted;
	bool paused;
	bool tx_pending;
};

int zx279132_idm_ring_prepare(void __iomem *nppt, struct zx279132_idm_ring *ring);
int zx279132_idm_send(struct zx279132_idm_ring *ring, const void *frame,
		      unsigned int len, unsigned int hw_port);
int zx279132_idm_recv(struct zx279132_idm_ring *ring, unsigned int hw_port,
		      u8 **packet);
int zx279132_idm_free_pkt(struct zx279132_idm_ring *ring, const u8 *packet,
			  unsigned int len);

void zx279132_idm_pause(struct zx279132_idm_ring *ring);
int zx279132_idm_resume(struct zx279132_idm_ring *ring);

int zx279132_ge_board_resources(struct zx279132_nppt_config *cfg,
				      struct zx279132_idm_ring *ring);
int zx279132_lan_set_cpu_mac(void __iomem *nppt, void __iomem *pps, const u8 *mac);
int zx279132_np_set_active_port(void __iomem *nppt, void __iomem *pps,
				unsigned int hw_port);

#endif
