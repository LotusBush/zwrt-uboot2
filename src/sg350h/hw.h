/* SPDX-License-Identifier: GPL-2.0 */
#ifndef BOOTWEB_HW_H
#define BOOTWEB_HW_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

/* Memory map (same standalone layout as G7615) */
#define FIT_LOAD_ADDR		0x8c000000UL
#define FIT_MAX_SIZE		0x01f00000UL /* 31 MiB */
#define FORCE_WEB_MAGIC_ADDR	0x8df00000UL
#define FORCE_WEB_MAGIC		0x5742585aU  /* "ZXBW" LE */

#define UPLOAD_BUF_ADDR		0x90000000UL
#define UPLOAD_MAX_SIZE		(96UL * 1024 * 1024)
#define RESTORE_MAX_SIZE	(112UL * 1024 * 1024)
/* Must NOT overlap the ZX279133 DMA arenas: BMU 0x94000000+20M,
 * SE-HASH 0x95400000+16M, IDM ring 0x96400000+12M.  0x96000000 was
 * overwriting the IDM ring while building the sysupgrade UBI image
 * -> network died right after flash.  Use free RAM above 0x97000000. */
#define SYNTH_UBI_ADDR		0x98000000UL
#define SYNTH_UBI_MAX_SIZE	(108UL * 1024 * 1024)

/* SoC MMIO bases */
#define SYSCTRL_BASE		0x10e00000UL
#define LSP0CRPM_BASE		0x10d00000UL
#define UART0_BASE		0x10d0d000UL
#define GPIO_BASE		0x10d10000UL
#define TOPCRM_BASE		0x10e10000UL
#define PINMUX1_BASE		0x10e20000UL
#define LSP1CRPM_BASE		0x14f00000UL
#define MDIO_BASE		0x14f01000UL
#define EFUSE_BASE		0x14f0d000UL
#define PON_BASE		0x17000000UL
#define NPPT_BASE		0x19000000UL
#define IDM_BASE		0x19280000UL
#define XPCS_BASE		0x1a000000UL
#define PPS_BASE		0x18000000UL
#define SERDES_BASE		0x16100000UL

/* SG350H GPIOs (all active-low, direct GPIO) */
#define GPIO_BTN_RESET		0U	/* gpio0.0 */
#define GPIO_BTN_WLAN		0U	/* unused */
#define GPIO_BTN_LED		0U	/* unused */
#define GPIO_LED_POWER		13U	/* gpio0.13 */
#define GPIO_LED_FAULT		34U	/* gpio2.2 (los) */
#define GPIO_LED_PON		63U	/* gpio3.15 */
#define GPIO_LED_WAN		66U	/* gpio4.2 (lan0) */
#define GPIO_LED_WLAN		38U	/* gpio2.6 (usb2) */

/* NAND geometry (256 MiB, 2K page, 64 pages/block = 128 KiB) */
#define NAND_PAGE_SIZE		2048U
#define NAND_OOB_SIZE		64U
#define NAND_PAGES_PER_BLK	64U
#define NAND_BLOCK_SIZE		(NAND_PAGE_SIZE * NAND_PAGES_PER_BLK)
#define NAND_TOTAL_BLOCKS	2048U

/* SG350H loader layout (third-party ZTE SDK device, same as zwrt-uboot2):
 * vendor zxboot reads BootImageNum=0 in others and boots the ZTE-slot FIT
 * in the loader slot = kernel0 front 2 MiB (0x200000..0x400000).
 * UBI = ubiconcat0 (0x400000, 30M) + ubiconcat1 (0x4c00000, 179M)
 *     = 209 MiB (0xd100000) on 1672 blocks. */
#define BOOTWEB_IH_NAME		"SG350H loader"
#define BOOTWEB_IH_NAME_LEN	13U

#define SG350H_LOADER_PHYS	0x00200000UL
#define SG350H_LOADER_SIZE	0x00200000UL
#define SG350H_ZTE_SLOT_HDR	0x1e0U

#define SG350H_UBI0_START_BLK	32U	/* 0x00400000 */
#define SG350H_UBI0_NR_BLKS	240U	/* 30 MiB */
#define SG350H_UBI1_START_BLK	608U	/* 0x04c00000 */
#define SG350H_UBI1_NR_BLKS	1432U	/* 179 MiB */
#define UBI_PART_START_BLK	SG350H_UBI0_START_BLK
#define UBI_PART_NR_BLKS	(SG350H_UBI0_NR_BLKS + SG350H_UBI1_NR_BLKS)
#define UBI_PART_MAX_BLKS	UBI_PART_NR_BLKS
#define UBI_DEFAULT_SEQ		0x5a584257U

/* Vendor U-Boot env at mtd1+0x180000: READ-ONLY (identity: ethaddr only).
 * SG350H does not use env to boot and never writes it. */
#define SG350H_ENV_PHYS		0x00180000UL
#define SG350H_ENV_SIZE		0x00020000UL
#define SG350H_ENV_HDR_LEN	4U
/* Full U-Boot env region at mtd1+0x180000: 4-byte LE CRC32 + 524284 bytes
 * of NUL-separated key=value text, zero padded (CONFIG_ENV_SIZE=0x80000). */
#define SG350H_ENV_REGION_PHYS	0x00180000UL
#define SG350H_ENV_REGION_SIZE	0x00080000UL
#ifdef SG350H_ENV_BOOT
#define SG350H_ENV_LOADER_PHYS	0x04300000UL
#define SG350H_ENV_LOADER_MAX	0x00100000UL
#define SG350H_ENV_BOOTCMD	"nand read 0x88000000 0x4300000 0x100000; bootm 0x88000000"
#else
#define SG350H_ENV_BOOTCMD	"bootm 0x88000000"
#endif

#define BOOTWEB_VERSION		"v1.0"
#define BOOTWEB_MAX_UIMAGE_SIZE	0x40000U

#define ZXBW_STATE_MAGIC	0x5742585aU
#define ZXBW_STATE_VERSION	1U
#define ZXBW_MODE_OWRT		0U
#define ZXBW_MODE_OEM_ONCE	1U
#define ZXBW_MODE_BOOTWEB	2U
#define ZXBW_FLAG_UBI_REBUILT	0x01U

struct zxbw_state {
	uint32_t magic;
	uint32_t version;
	uint32_t mode;
	uint8_t  mac[6];
	uint8_t  mac_valid;
	uint8_t  reserved0;
	char     sn[32];
	uint32_t crc32;
};

struct mtd_info_entry {
	const char *name;
	uint32_t offset;
	uint32_t size;
};

void dcache_clean_range(const void *addr, size_t len);
void dcache_inval_range(void *addr, size_t len);
void dcache_clean_inval_range(void *addr, size_t len);
void icache_inval_all(void);
uint64_t read_cntfrq(void);
uint64_t read_cntpct(void);

static inline uint32_t mmio_r32(uintptr_t addr) { return *(volatile uint32_t *)addr; }
static inline void mmio_w32(uintptr_t addr, uint32_t val) { *(volatile uint32_t *)addr = val; }
static inline uint16_t be16_r(const void *p) { const uint8_t *b = p; return ((uint16_t)b[0] << 8) | b[1]; }
static inline uint32_t be32_r(const void *p) { const uint8_t *b = p; return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3]; }
static inline void be32_w(void *p, uint32_t v) { uint8_t *b = p; b[0] = v >> 24; b[1] = v >> 16; b[2] = v >> 8; b[3] = v; }
static inline uint16_t le16_r(const void *p) { const uint8_t *b = p; return (uint16_t)b[0] | ((uint16_t)b[1] << 8); }
static inline uint32_t le32_r(const void *p) { const uint8_t *b = p; return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }
static inline void le32_w(void *p, uint32_t v) { uint8_t *b = p; b[0] = v; b[1] = v >> 8; b[2] = v >> 16; b[3] = v >> 24; }

void *bw_memcpy(void *dst, const void *src, size_t n);
void *bw_memset(void *s, int c, size_t n);
const char *bw_strstr(const char *h, const char *n);
int bw_memcmp(const void *a, const void *b, size_t n);
size_t bw_strlen(const char *s);
int bw_strcmp(const char *a, const char *b);
int bw_strncmp(const char *a, const char *b, size_t n);
void bw_strlcpy(char *dst, const char *src, size_t dstsz);

void timer_init(void);
void udelay(uint32_t us);
void mdelay(uint32_t ms);
uint64_t get_time_ms(void);
void uart_putc(char c);
void uart_puts(const char *s);
void uart_flush(void);
void bprintf(const char *fmt, ...);
int bsnprintf(char *buf, size_t sz, const char *fmt, ...);
int bvsnprintf(char *buf, size_t sz, const char *fmt, va_list ap);

struct ubi_vol_entry {
	char name[64];
	uint32_t vol_id;
	uint32_t reserved_pebs;
	uint32_t used_bytes;
	uint8_t dynamic;
};
int ubi_list_volumes(struct ubi_vol_entry *out, int max);
int ubi_read_volume(const char *name, uint8_t *dst, uint32_t max, uint32_t *size_out);
int flash_raw_ubi_region(uint32_t start_blk, uint32_t nr_blks, const uint8_t *ubi, size_t ubi_len, char *msg_buf, size_t msg_sz);
int flash_sysupgrade_dynamic(const uint8_t *tar, size_t tar_len, char *msg_buf, size_t msg_sz);
int ubi_rebuild_region(uint32_t start_blk, uint32_t nr_blks, char *msg_buf, size_t msg_sz);
int su_scan_dtb(const uint8_t *dtb, uint32_t dtb_len, uint32_t *kern_off, uint32_t *kern_size, uint32_t *ubi_off, uint32_t *ubi_size);
int load_current_dtb(uint8_t *dtb, uint32_t max, uint32_t *dtb_len);
struct su_part;
int su_parse_parts(const uint8_t *dtb, uint32_t dtb_len, struct su_part *out, int max);
int su_gate_range(const uint8_t *dtb, uint32_t dtb_len, uint32_t off, uint32_t size, char *msg, size_t msg_sz);
int restore_full_selective(const uint8_t *img, size_t img_len, const uint8_t *dtb, uint32_t dtb_len, char *msg, size_t msg_sz);
int restore_full_chunk(uint32_t off, const uint8_t *buf, uint32_t len, char *msg, size_t msg_sz);

void gpio_init(void);
int gpio_get(uint32_t pin);
void gpio_config_input(uint32_t pin);
int recovery_button_pressed(void);
void gpio_set_output(uint32_t pin, int high);
void led_set(uint32_t pin, int on);
void soc_reset(void);

uint32_t crc32_ieee(const void *data, size_t len);
extern char g_ubi_dbg[200];
extern uint32_t g_eth_rx_cnt, g_eth_tx_cnt;
void wdt_feed(void);
uint32_t crc32_ubi_raw(uint32_t init, const void *data, size_t len);
void sha1_sum(const void *data, size_t len, uint8_t out[20]);

int nand_init(uint8_t id_out[4]);
int nand_block_is_bad(uint32_t block);
int nand_read_page(uint32_t block, uint32_t page, uint8_t *buf);
int nand_erase_block(uint32_t block);
void nand_set_pump(void (*fn)(void));
extern int g_nand_raw;
void nand_restore_raw(int enable);
int nand_write_page(uint32_t block, uint32_t page, const uint8_t *buf);
int sg350h_env_get_bootcmd(char *out, uint32_t outlen);
int sg350h_env_set_bootcmd(const char *cmd, char *err, uint32_t errlen);
int nand_read_mtd_range(uint32_t mtd_idx, uint32_t offset, uint8_t *out, uint32_t len);
const struct mtd_info_entry *get_mtd_table(uint32_t *count);
int hw_is_f7610m0(void);
int hw_is_hx5_fm1pro(void);
int hw_is_g7611v2(void);
int hw_is_g7715v5(void);
int hw_is_g7615_ct(void);
const char *hw_get_model_name(void);

int zxbw_load_state(struct zxbw_state *st);
int zxbw_save_state(const struct zxbw_state *st);
void zxbw_get_identity(uint8_t mac[6], char sn[32]);
void ubi_invalidate_cache(void);
void ubi_get_status(int *ubi_ready, int *fw_ok, uint32_t *bad_cnt,
		    uint32_t *kernel_bytes, uint32_t *avg_ec);
int ubi_rebuild_partition(char *msg_buf, size_t msg_sz);
int mtd8_load_fit_to_ram(uintptr_t dst_addr, uint32_t *out_size);
int mtd8_flash_image(const uint8_t *img, size_t img_len, char *msg_buf, size_t msg_sz);
int bootweb_self_update(const uint8_t *img, size_t img_len, char *msg_buf, size_t msg_sz);
int mtd_restore_partition(uint32_t mtd_idx, const uint8_t *img, size_t img_len,
			  char *msg_buf, size_t msg_sz);

void bootweb_server_run(const uint8_t mac[6], const char *sn);
void web_request_exit(void);

#endif
