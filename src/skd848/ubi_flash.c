/* SPDX-License-Identifier: GPL-2.0 */
#include "hw.h"
#include "fit.h"
#include "board.h"
#include "webapi.h"

#define UBI_EC_MAGIC		0x55424923U /* "UBI#" */
#define UBI_VID_MAGIC		0x55424921U /* "UBI!" */
#define UBI_LAYOUT_VOL_ID	0x7fffefffU
#define UBI_LEB_SIZE		(NAND_BLOCK_SIZE - 2U * NAND_PAGE_SIZE) /* 126976 */
#define UBI_VTBL_RECS		128U
#define UBI_VTBL_REC_SZ		172U
#define UBI_VID_DYNAMIC		1U
#define UBI_VTBL_AUTORESIZE	0x01U

#define FDT_MAGIC		0xd00dfeedU
#define FDT_BEGIN_NODE		1U
#define FDT_END_NODE		2U
#define FDT_PROP		3U
#define FDT_NOP			4U
#define FDT_END			9U

/* SKD848 layout: UBI = ubiconcat0 (30M @0x400000) + ubiconcat1a (12M @0x4c00000)
 * + ubiconcat1b (160M @0x5c00000) = 202 MiB on 1616 blocks.  wlan 4 MiB
 * @0x5800000 is preserved as a separate read-only JFFS2 partition holding
 * MT7915_EEPROM.bin and GN28L95_datas calibration. */
char g_ubi_dbg[200];
static uint32_t g_ubi_start_blk;	/* 0 (logical) */
static uint32_t g_ubi_nr_blks;
static int g_ubi_region_done;

static uint32_t ubi_phys_blk(uint32_t i)
{
	if (i < SKD848_UBI0_NR_BLKS)
		return SKD848_UBI0_START_BLK + i;
	i -= SKD848_UBI0_NR_BLKS;
	if (i < SKD848_UBI1A_NR_BLKS)
		return SKD848_UBI1A_START_BLK + i;
	i -= SKD848_UBI1A_NR_BLKS;
	return SKD848_UBI1B_START_BLK + i;
}

static void ubi_region_init(void)
{
	if (g_ubi_region_done)
		return;
	g_ubi_region_done = 1;
	g_ubi_start_blk = 0;
	g_ubi_nr_blks = UBI_PART_NR_BLKS;
}

static uint32_t ubi_min_good(uint32_t nr_blks)
{
	return nr_blks - nr_blks / 16U;
}

static int parse_hex_byte(const char *s, uint8_t *out)
{
	int i;
	uint8_t v = 0;
	for (i = 0; i < 2; i++) {
		char c = s[i];
		v <<= 4;
		if (c >= '0' && c <= '9') v |= (uint8_t)(c - '0');
		else if (c >= 'a' && c <= 'f') v |= (uint8_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') v |= (uint8_t)(c - 'A' + 10);
		else return -1;
		*out = v;
	}
	return 0;
}

static int read_raw_range(uint32_t off, uint8_t *out, uint32_t len)
{
	uint32_t blk = off / NAND_BLOCK_SIZE, boff = off % NAND_BLOCK_SIZE, done = 0;
	while (done < len) {
		if (boff == 0 && len - done >= NAND_PAGE_SIZE) {
			/* fall through to page loop */
		}
		{
			uint32_t page = boff / NAND_PAGE_SIZE, in = boff % NAND_PAGE_SIZE;
			uint8_t pg[NAND_PAGE_SIZE];
			uint32_t take = NAND_PAGE_SIZE - in;
			if (take > len - done) take = len - done;
			if (nand_read_page(blk, page, pg) != 0)
				return -1;
			bw_memcpy(out + done, pg + in, take);
			done += take;
			boff += take;
			if (boff >= NAND_BLOCK_SIZE) { boff = 0; blk++; }
		}
	}
	return 0;
}

/* Best-effort MAC/SN from the vendor env "ethaddr=" (fallback: fixed MAC). */
void zxbw_get_identity(uint8_t mac[6], char sn[32])
{
	/* No env parsing (SKD848 has no env boot; vendor env is auto-repaired
	 * and not ours). Fall back to the board's known MAC. */
	static const uint8_t def[6] = { 0x34, 0xaa, 0x31, 0xfe, 0xe9, 0x90 };
	int k;
	for (k = 0; k < 6; k++) mac[k] = def[k];
	bw_strlcpy(sn, "SKD848", 32);
}

int zxbw_load_state(struct zxbw_state *st)
{
	bw_memset(st, 0, sizeof(*st));
	st->magic = ZXBW_STATE_MAGIC;
	st->version = ZXBW_STATE_VERSION;
	st->mode = ZXBW_MODE_OWRT;
	return -1;
}

int zxbw_save_state(const struct zxbw_state *st_in)
{
	(void)st_in;
	return 0;
}

static int parse_ec_hdr(const uint8_t *ec, uint64_t *ec_out, uint32_t *seq_out)
{
	uint32_t magic = be32_r(ec + 0);
	uint8_t ver = ec[4];
	uint32_t vid_off = be32_r(ec + 16);
	uint32_t data_off = be32_r(ec + 20);
	uint32_t crc = be32_r(ec + 60);

	if (magic != UBI_EC_MAGIC || ver != 1)
		return -1;
	if (vid_off != NAND_PAGE_SIZE || data_off != 2U * NAND_PAGE_SIZE)
		return -1;
	if (crc32_ubi_raw(0xffffffffU, ec, 60) != crc)
		return -1;

	if (ec_out)
		*ec_out = ((uint64_t)be32_r(ec + 8) << 32) | be32_r(ec + 12);
	if (seq_out)
		*seq_out = be32_r(ec + 24);
	return 0;
}

static int parse_vid_hdr(const uint8_t *vid, uint32_t *vol_id, uint32_t *lnum,
			 uint8_t *vol_type, uint8_t *copy_flag,
			 uint32_t *data_size, uint32_t *data_crc, uint64_t *sqnum)
{
	uint32_t magic = be32_r(vid + 0);
	uint8_t ver = vid[4];
	uint32_t crc = be32_r(vid + 60);

	if (magic != UBI_VID_MAGIC || ver != 1)
		return -1;
	if (crc32_ubi_raw(0xffffffffU, vid, 60) != crc)
		return -1;

	*vol_type = vid[5];
	*copy_flag = vid[6];
	*vol_id = be32_r(vid + 8);
	*lnum = be32_r(vid + 12);
	*data_size = be32_r(vid + 20);
	*data_crc = be32_r(vid + 32);
	*sqnum = ((uint64_t)be32_r(vid + 48) << 32) | be32_r(vid + 52);
	return 0;
}

static int find_kernel_vol_from_vtbl(const uint8_t *vtbl, uint32_t *vol_id_out)
{
	uint32_t i;
	for (i = 0; i < UBI_VTBL_RECS; i++) {
		const uint8_t *rec = vtbl + i * UBI_VTBL_REC_SZ;
		uint32_t crc = be32_r(rec + 168);
		uint32_t res_pebs = be32_r(rec + 0);
		uint16_t nlen = be16_r(rec + 14);
		if (crc32_ubi_raw(0xffffffffU, rec, 168) != crc)
			continue;
		if (res_pebs == 0 || nlen == 0 || nlen > 127)
			continue;
		if (nlen == 6 && bw_memcmp(rec + 16, "kernel", 6) == 0) {
			*vol_id_out = i;
			return 0;
		}
	}
	return -1;
}

/* ---------- Bad-block cache & 1612-block UBI scanner ---------- */
static uint8_t s_bad_inited;
static uint8_t s_bad_blk[UBI_PART_MAX_BLKS];

static uint16_t g_k_peb[UBI_PART_MAX_BLKS];
static uint64_t g_k_sq[UBI_PART_MAX_BLKS];

static uint32_t g_vid_vol[UBI_PART_MAX_BLKS];
static uint32_t g_vid_lnum[UBI_PART_MAX_BLKS];
static uint64_t g_vid_sq[UBI_PART_MAX_BLKS];

struct ubi_status_cache {
	int valid;
	int ubi_ready;
	int fw_ok;
	uint32_t bad_cnt;
	uint32_t kernel_bytes;
	uint32_t avg_ec;
	uint32_t active_seq;
};
static struct ubi_status_cache s_ubi_cache;

static int is_part_block_bad(uint32_t idx)
{
	if (!s_bad_inited) {
		uint32_t i;
		ubi_region_init();
		for (i = 0; i < g_ubi_nr_blks; i++)
			s_bad_blk[i] = nand_block_is_bad(ubi_phys_blk(i)) ? 1U : 0U;
		s_bad_inited = 1;
	}
	return s_bad_blk[idx] ? 1 : 0;
}

static uint8_t s_vol_cache_valid;
static int s_vol_cache_n;
static struct ubi_vol_entry s_vol_cache[16];
static int ubi_list_volumes_scan(struct ubi_vol_entry *out, int max);

void ubi_invalidate_cache(void)
{
	s_ubi_cache.valid = 0;
	s_vol_cache_valid = 0;
}

static int scan_ubi_kernel_fast(uint32_t *k_vol_out, uint32_t *k_lebs_out)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t i;
	uint16_t vtbl_peb[2] = { 0xffff, 0xffff };
	uint64_t vtbl_sq[2] = { 0, 0 };
	uint32_t k_vol = 0;
	int have_vtbl = 0;

	ubi_region_init();
	for (i = 0; i < g_ubi_nr_blks; i++) {
		g_k_peb[i] = 0xffff;
		g_k_sq[i] = 0;
		g_vid_vol[i] = 0xffffffffU;
	}

	/* Single-pass scan: read VID header (page 1) across all good blocks */
	for (i = 0; i < g_ubi_nr_blks; i++) {
		uint32_t blk = ubi_phys_blk(i);
		uint32_t vid_vol = 0, lnum = 0, dsz = 0, dcrc = 0;
		uint8_t vtype = 0, cflag = 0;
		uint64_t sq = 0;

		if (is_part_block_bad(i))
			continue;
		if (nand_read_page(blk, 1, pg) != 0)
			continue;
		if (parse_vid_hdr(pg, &vid_vol, &lnum, &vtype, &cflag,
				  &dsz, &dcrc, &sq) != 0)
			continue;

		g_vid_vol[i] = vid_vol;
		g_vid_lnum[i] = lnum;
		g_vid_sq[i] = sq;

		if (vid_vol == UBI_LAYOUT_VOL_ID && lnum < 2) {
			if (vtbl_peb[lnum] == 0xffff || sq >= vtbl_sq[lnum]) {
				vtbl_peb[lnum] = (uint16_t)blk;
				vtbl_sq[lnum] = sq;
				have_vtbl = 1;
			}
		}
	}

	if (!have_vtbl)
		return -1;

	/* Read vtbl from LEB 0 or LEB 1 (fits in 11 pages: 128*172 = 22016 B) */
	{
		static uint8_t vtbl_buf[11 * NAND_PAGE_SIZE];
		int v_ok = 0;
		for (i = 0; i < 2; i++) {
			uint32_t p;
			if (vtbl_peb[i] == 0xffff)
				continue;
			v_ok = 1;
			for (p = 0; p < 11; p++) {
				if (nand_read_page(vtbl_peb[i], 2 + p,
						   vtbl_buf + p * NAND_PAGE_SIZE) != 0) {
					v_ok = 0;
					break;
				}
			}
			if (v_ok && find_kernel_vol_from_vtbl(vtbl_buf, &k_vol) == 0)
				break;
			v_ok = 0;
		}
		if (!v_ok)
			return -1;
	}

	/* Resolve k_vol PEB map entirely in memory from single-pass cache */
	{
		uint32_t max_lnum = 0;
		int any = 0;
		for (i = 0; i < g_ubi_nr_blks; i++) {
			uint32_t lnum;
			uint64_t sq;
			if (g_vid_vol[i] != k_vol)
				continue;
			lnum = g_vid_lnum[i];
			sq = g_vid_sq[i];
			if (lnum >= g_ubi_nr_blks)
				continue;
			if (g_k_peb[lnum] == 0xffff || sq >= g_k_sq[lnum]) {
				g_k_peb[lnum] = (uint16_t)(ubi_phys_blk(i));
				g_k_sq[lnum] = sq;
				if (!any || lnum + 1 > max_lnum)
					max_lnum = lnum + 1;
				any = 1;
			}
		}
		if (!any)
			return -1;
		if (k_vol_out)
			*k_vol_out = k_vol;
		if (k_lebs_out)
			*k_lebs_out = max_lnum;
	}
	return 0;
}

static int verify_kernel_fit_header(uint32_t *kernel_bytes_out)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t total_sz;

	if (kernel_bytes_out)
		*kernel_bytes_out = 0;
	if (nand_read_page(0x02200000U / NAND_BLOCK_SIZE, 0, pg) != 0)
		return -1;
	if (be32_r(pg + 0x1e0) != FDT_MAGIC)
		return -1;
	total_sz = be32_r(pg + 0x1e0 + 4);
	if (total_sz < 64 || total_sz > 0x01f00000U)
		return -1;
	if (kernel_bytes_out)
		*kernel_bytes_out = total_sz;
	return 0;
}

void ubi_get_status(int *ubi_ready, int *fw_ok, uint32_t *bad_cnt,
		    uint32_t *kernel_bytes, uint32_t *avg_ec)
{
	if (!s_ubi_cache.valid) {
		static uint8_t pg[NAND_PAGE_SIZE];
		static uint32_t ec_seq[UBI_PART_MAX_BLKS];
		static uint8_t ec_ok[UBI_PART_MAX_BLKS];
		uint32_t i, bad = 0, good = 0;
		uint32_t ec_valid = 0;
		uint64_t ec_sum = 0;
		uint32_t cands[8];
		uint32_t cand_cnt[8];
		uint32_t ncand = 0, best_seq = 0, best_hits = 0;
		int ready = 0, f_ok = 0;
		uint32_t kbytes = 0;

		ubi_region_init();
		bw_memset(ec_ok, 0, sizeof(ec_ok));
		bw_memset(cands, 0, sizeof(cands));
		bw_memset(cand_cnt, 0, sizeof(cand_cnt));

		for (i = 0; i < g_ubi_nr_blks; i++) {
			uint32_t blk = ubi_phys_blk(i);
			uint64_t ec_val = 0;
			uint32_t seq = 0;

			if (is_part_block_bad(i)) {
				bad++;
				continue;
			}
			good++;
			if ((i % 128U) == 0U)
				bprintf("[UBI] scan %u/%u blk=%u\n", i, g_ubi_nr_blks, blk);
			if ((i % 8U) == 0U)
				nand_pump_service();

			if (nand_read_page(blk, 0, pg) != 0)
				continue;
			if (parse_ec_hdr(pg, &ec_val, &seq) != 0)
				continue;

			ec_ok[i] = 1U;
			ec_seq[i] = seq;
			ec_sum += ec_val;
			ec_valid++;

			{
				uint32_t c;
				int found = 0;
				for (c = 0; c < ncand; c++) {
					if (cands[c] == seq) {
						cand_cnt[c]++;
						found = 1;
						break;
					}
				}
				if (!found && ncand < 8U) {
					cands[ncand] = seq;
					cand_cnt[ncand] = 1U;
					ncand++;
				}
			}
		}

		for (i = 0; i < ncand; i++) {
			if (cand_cnt[i] > best_hits) {
				best_hits = cand_cnt[i];
				best_seq = cands[i];
			}
		}

		/* image_seq is only a hint: this ZWRT UBI has image_seq == 0 on
		 * every PEB (ec=1669 all valid, seq=0).  Do not require != 0. */
		if (best_hits > 0 && g_ubi_nr_blks > 0) {
			uint32_t matches = 0;
			for (i = 0; i < g_ubi_nr_blks; i++) {
				if (ec_ok[i] && ec_seq[i] == best_seq)
					matches++;
			}
			/* UBI ready: almost every good block carries an EC header
			 * with the dominant sequence number (covers both the
			 * 128 MiB ZWRT conservative UBI and legacy layouts). */
			if (good >= ubi_min_good(g_ubi_nr_blks) &&
			    matches + 2U >= good)
				ready = 1;
		}

		/* Legacy layout has the kernel FIT stored inside UBI; the dynamic
		 * ZWRT layout has it in its own MTD partition, so skip the extra
		 * in-UBI kernel scan there. */
		if (verify_kernel_fit_header(&kbytes) == 0)
			f_ok = 1;

		{
			/* nand_read_page writes a full NAND page (2048 B): the old
			 * dbg[8] smashed 2 KiB of caller stack (crashes in
			 * bootweb_server_run / h_status). */
			static uint8_t dbg[NAND_PAGE_SIZE];
			bw_memset(dbg, 0, sizeof(dbg));
			if (nand_read_page(ubi_phys_blk(0), 0, dbg) != 0)
				bw_memset(dbg, 0, sizeof(dbg));
			bsnprintf(g_ubi_dbg, sizeof(g_ubi_dbg),
			          "[UBI] good=%u bad=%u ec=%u seq=0x%x hits=%u ready=%d fw=%d kb=%u blk32=%02x%02x%02x%02x",
			          good, bad, ec_valid, best_seq, best_hits, ready, f_ok,
			          kbytes, dbg[0], dbg[1], dbg[2], dbg[3]);
			bprintf("%s\n", g_ubi_dbg);
		}
		s_ubi_cache.ubi_ready = ready;
		s_ubi_cache.fw_ok = f_ok;
		s_ubi_cache.bad_cnt = bad;
		s_ubi_cache.kernel_bytes = kbytes;
		s_ubi_cache.avg_ec = ec_valid ? (uint32_t)(ec_sum / ec_valid) : 1U;
		s_ubi_cache.active_seq = ready ? best_seq : 0U;
		s_ubi_cache.valid = 1;
	}

	if (ubi_ready)
		*ubi_ready = s_ubi_cache.ubi_ready;
	if (fw_ok)
		*fw_ok = s_ubi_cache.fw_ok;
	if (bad_cnt)
		*bad_cnt = s_ubi_cache.bad_cnt;
	if (kernel_bytes)
		*kernel_bytes = s_ubi_cache.kernel_bytes;
	if (avg_ec)
		*avg_ec = s_ubi_cache.avg_ec;
}

int mtd8_check_ubi(uint32_t *bad_cnt, uint32_t *kernel_bytes, uint32_t *avg_ec)
{
	int ready = 0, f_ok = 0;
	ubi_get_status(&ready, &f_ok, bad_cnt, kernel_bytes, avg_ec);
	return (ready && f_ok) ? 0 : -1;
}

/* Fast boot-time UBI probe: sample the lead PEBs of both UBI spans for a
 * valid UBI EC header (magic + CRC).  Stock firmware has a FIT header at
 * kernel0 but no UBI at all, so this is the reliable signal that a WRT
 * system was flashed.  Avoids the 1616-block full scan at boot. */
int skd848_ubi_present(void)
{
	static const uint32_t starts[] = { SKD848_UBI0_START_BLK, SKD848_UBI1A_START_BLK, SKD848_UBI1B_START_BLK };
	static const uint32_t counts[] = { 16U, 4U, 4U };
	uint8_t pg[NAND_PAGE_SIZE];
	uint32_t s, i;

	for (s = 0; s < sizeof(starts) / sizeof(starts[0]); s++) {
		for (i = 0; i < counts[s]; i++) {
			uint32_t blk = starts[s] + i;
			uint64_t ec = 0;
			uint32_t seq = 0;
			if (nand_read_page(blk, 0, pg) != 0)
				continue;
			if (parse_ec_hdr(pg, &ec, &seq) == 0)
				return 1;
		}
	}
	return 0;
}

/* ---------- Runtime FIT & inner DTB patcher (for legacy 48M -> 201.5M) ---------- */
static void build_clean_ec_page(uint8_t *pg, uint64_t ec, uint32_t img_seq)
{
	uint32_t crc;
	bw_memset(pg, 0xff, NAND_PAGE_SIZE);
	bw_memset(pg, 0, 64);
	be32_w(pg + 0, UBI_EC_MAGIC);
	pg[4] = 1;
	be32_w(pg + 8, (uint32_t)(ec >> 32));
	be32_w(pg + 12, (uint32_t)ec);
	be32_w(pg + 16, NAND_PAGE_SIZE);
	be32_w(pg + 20, 2U * NAND_PAGE_SIZE);
	be32_w(pg + 24, img_seq);
	crc = crc32_ubi_raw(0xffffffffU, pg, 60);
	be32_w(pg + 60, crc);
}

static void build_vid_page(uint8_t *pg, uint32_t vol_id, uint32_t lnum)
{
	uint32_t crc;
	bw_memset(pg, 0xff, NAND_PAGE_SIZE);
	bw_memset(pg, 0, 64);
	be32_w(pg + 0, UBI_VID_MAGIC);
	pg[4] = 1;
	pg[5] = UBI_VID_DYNAMIC;
	pg[7] = (vol_id == UBI_LAYOUT_VOL_ID) ? 5U : 0U;
	be32_w(pg + 8, vol_id);
	be32_w(pg + 12, lnum);
	crc = crc32_ubi_raw(0xffffffffU, pg, 60);
	be32_w(pg + 60, crc);
}

static void build_vtbl_rec(uint8_t *rec, uint32_t res_pebs, const char *name, uint8_t flags)
{
	uint32_t nlen = name ? (uint32_t)bw_strlen(name) : 0;
	uint32_t crc;
	bw_memset(rec, 0, UBI_VTBL_REC_SZ);
	if (nlen > 0) {
		be32_w(rec + 0, res_pebs);
		be32_w(rec + 4, 1);
		rec[12] = UBI_VID_DYNAMIC;
		rec[14] = (uint8_t)(nlen >> 8);
		rec[15] = (uint8_t)nlen;
		bw_memcpy(rec + 16, name, nlen);
		rec[144] = flags;
	}
	crc = crc32_ubi_raw(0xffffffffU, rec, 168);
	be32_w(rec + 168, crc);
}

static int parse_octal(const uint8_t *p, size_t n, uint64_t *val_out)
{
	size_t i = 0;
	uint64_t v = 0;
	while (i < n && (p[i] == ' ' || p[i] == '\0'))
		i++;
	while (i < n && p[i] >= '0' && p[i] <= '7') {
		v = (v << 3) | (uint64_t)(p[i] - '0');
		i++;
	}
	*val_out = v;
	return 0;
}

static int tar_ends_with(const char *name, const char *suffix)
{
	size_t nl = bw_strlen(name);
	size_t sl = bw_strlen(suffix);
	if (nl < sl)
		return 0;
	return bw_strcmp(name + nl - sl, suffix) == 0;
}

static int build_ubi_from_sysupgrade(const uint8_t *tar, size_t tar_len,
				     uint8_t *out_ubi, size_t *out_len,
				     char *msg_buf, size_t msg_sz)
{
	const uint8_t *kern_ptr = NULL, *root_ptr = NULL;
	size_t kern_len = 0, root_len = 0;
	size_t pos = 0;
	uint32_t k_pebs, r_pebs, total_pebs, peb_idx = 0, i;
	uint32_t img_seq = UBI_DEFAULT_SEQ;

	while (pos + 512 <= tar_len) {
		const uint8_t *hdr = tar + pos;
		uint64_t fsz = 0;
		size_t adv;
		int all_zero = 1;

		for (i = 0; i < 512; i++) {
			if (hdr[i] != 0) {
				all_zero = 0;
				break;
			}
		}
		if (all_zero)
			break;
		if (bw_memcmp(hdr + 257, "ustar", 5) != 0) {
			bsnprintf(msg_buf, msg_sz, "sysupgrade 固件格式无效");
			return -1;
		}
		parse_octal(hdr + 124, 12, &fsz);
		pos += 512;
		if (fsz > tar_len - pos) {
			bsnprintf(msg_buf, msg_sz, "sysupgrade 固件包不完整");
			return -1;
		}
		if (hdr[156] == '0' || hdr[156] == '\0') {
			char name[104];
			bw_memcpy(name, hdr, 100);
			name[100] = '\0';
			if (tar_ends_with(name, "/kernel")) {
				kern_ptr = tar + pos;
				kern_len = (size_t)fsz;
			} else if (tar_ends_with(name, "/root")) {
				root_ptr = tar + pos;
				root_len = (size_t)fsz;
			}
		}
		adv = ((size_t)fsz + 511U) & ~511U;
		pos += adv;
	}

	if (!kern_ptr || !root_ptr || kern_len < 64 || root_len < 4096) {
		bsnprintf(msg_buf, msg_sz, "固件包缺少 kernel 或 root 内容");
		return -1;
	}
	if (be32_r(kern_ptr) != FDT_MAGIC || bw_memcmp(root_ptr, "hsqs", 4) != 0) {
		bsnprintf(msg_buf, msg_sz, "内核 FIT 或 SquashFS 校验头部无效");
		return -1;
	}

	k_pebs = (uint32_t)((kern_len + UBI_LEB_SIZE - 1U) / UBI_LEB_SIZE);
	r_pebs = (uint32_t)((root_len + UBI_LEB_SIZE - 1U) / UBI_LEB_SIZE);
	total_pebs = 2U + k_pebs + r_pebs;
	if ((size_t)total_pebs * NAND_BLOCK_SIZE > SYNTH_UBI_MAX_SIZE) {
		bsnprintf(msg_buf, msg_sz, "合成 UBI 体积超出内存缓存限制");
		return -1;
	}

	/* Build vtbl payload once */
	static uint8_t vtbl_data[UBI_VTBL_RECS * UBI_VTBL_REC_SZ];
	for (i = 0; i < UBI_VTBL_RECS; i++)
		build_vtbl_rec(vtbl_data + i * UBI_VTBL_REC_SZ, 0, NULL, 0);
	build_vtbl_rec(vtbl_data + 0 * UBI_VTBL_REC_SZ, k_pebs, "kernel", 0x00);
	build_vtbl_rec(vtbl_data + 1 * UBI_VTBL_REC_SZ, r_pebs, "rootfs", 0x00);
	build_vtbl_rec(vtbl_data + 2 * UBI_VTBL_REC_SZ, 9U, "rootfs_data", UBI_VTBL_AUTORESIZE);

	/* PEB 0..1: layout volume */
	for (i = 0; i < 2; i++) {
		uint8_t *peb = out_ubi + (size_t)peb_idx * NAND_BLOCK_SIZE;
		bw_memset(peb, 0xff, NAND_BLOCK_SIZE);
		build_clean_ec_page(peb, 0, img_seq);
		build_vid_page(peb + NAND_PAGE_SIZE, UBI_LAYOUT_VOL_ID, i);
		bw_memcpy(peb + 2U * NAND_PAGE_SIZE, vtbl_data, sizeof(vtbl_data));
		peb_idx++;
	}

	/* kernel LEBs */
	for (i = 0; i < k_pebs; i++) {
		uint8_t *peb = out_ubi + (size_t)peb_idx * NAND_BLOCK_SIZE;
		size_t off = (size_t)i * UBI_LEB_SIZE;
		size_t cp = kern_len - off;
		if (cp > UBI_LEB_SIZE)
			cp = UBI_LEB_SIZE;
		bw_memset(peb, 0xff, NAND_BLOCK_SIZE);
		build_clean_ec_page(peb, 0, img_seq);
		build_vid_page(peb + NAND_PAGE_SIZE, 0U, i);
		bw_memcpy(peb + 2U * NAND_PAGE_SIZE, kern_ptr + off, cp);
		peb_idx++;
	}

	/* rootfs LEBs */
	for (i = 0; i < r_pebs; i++) {
		uint8_t *peb = out_ubi + (size_t)peb_idx * NAND_BLOCK_SIZE;
		size_t off = (size_t)i * UBI_LEB_SIZE;
		size_t cp = root_len - off;
		if (cp > UBI_LEB_SIZE)
			cp = UBI_LEB_SIZE;
		bw_memset(peb, 0xff, NAND_BLOCK_SIZE);
		build_clean_ec_page(peb, 0, img_seq);
		build_vid_page(peb + NAND_PAGE_SIZE, 1U, i);
		bw_memcpy(peb + 2U * NAND_PAGE_SIZE, root_ptr + off, cp);
		peb_idx++;
	}

	*out_len = (size_t)total_pebs * NAND_BLOCK_SIZE;
	bprintf("[SKD848] Synthesized UBI from sysupgrade: kernel=%uB(%u), rootfs=%uB(%u), total=%u PEBs\n",
		(unsigned)kern_len, k_pebs, (unsigned)root_len, r_pebs, total_pebs);
	return 0;
}

static int is_page_all_ff(const uint8_t *pg)
{
	uint32_t i;
	for (i = 0; i < NAND_PAGE_SIZE; i += 4) {
		if (le32_r(pg + i) != 0xffffffffU)
			return 0;
	}
	return 1;
}

int ubi_rebuild_region(uint32_t start_blk, uint32_t nr_blks,
		       char *msg_buf, size_t msg_sz)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t i, good = 0, formatted = 0;

	ubi_region_init();
	bprintf("[SKD848] Rebuilding unified UBI (%u blocks)...\n", nr_blks);

	(void)start_blk;
	nr_blks = g_ubi_nr_blks;
	for (i = 0; i < nr_blks; i++) {
		uint32_t blk = ubi_phys_blk(i);
		uint64_t old_ec = 0, new_ec = 1ULL;

		if (is_part_block_bad(i))
			continue;
		good++;

		if (nand_read_page(blk, 0, pg) == 0 && parse_ec_hdr(pg, &old_ec, NULL) == 0)
			new_ec = old_ec + 1ULL;

		if (nand_erase_block(blk) != 0) {
			ubi_invalidate_cache();
			bsnprintf(msg_buf, msg_sz, "重建 UBI 失败：擦除物理块 %u 出错", blk);
			return -1;
		}
		build_clean_ec_page(pg, new_ec, UBI_DEFAULT_SEQ);
		if (nand_write_page(blk, 0, pg) != 0) {
			ubi_invalidate_cache();
			bsnprintf(msg_buf, msg_sz, "重建 UBI 失败：写入头部 %u 出错", blk);
			return -1;
		}
		if (nand_read_page(blk, 0, pg) != 0 || be32_r(pg) != UBI_EC_MAGIC) {
			ubi_invalidate_cache();
			bsnprintf(msg_buf, msg_sz, "重建 UBI 失败：回读校验 %u 出错", blk);
			return -1;
		}
		formatted++;
		web_job_progress("write", i + 1U, nr_blks);
		if ((formatted % 128U) == 0U || i + 1U == nr_blks)
			bprintf("[SKD848] UBI rebuild progress: %u / %u blocks\n",
				i + 1U, nr_blks);
	}
	if (good < ubi_min_good(nr_blks)) {
		ubi_invalidate_cache();
		bsnprintf(msg_buf, msg_sz, "可用闪存好块不足 (%u < %u)",
		          good, ubi_min_good(nr_blks));
		return -1;
	}

	ubi_invalidate_cache();
	bsnprintf(msg_buf, msg_sz, "重建 UBI 完成，请继续选择固件上传刷机");
	return 0;
}

int ubi_rebuild_partition(char *msg_buf, size_t msg_sz)
{
	ubi_region_init();
	return ubi_rebuild_region(0, g_ubi_nr_blks,
				  msg_buf, msg_sz);
}

/* Firmware flashing rule: check whether UBI is already formatted; if not,
 * create it automatically; if it already exists, keep/use it as is. */
static int su_ensure_ubi(char *msg, size_t sz)
{
	int ready = 0;
	char uem[160];

	ubi_get_status(&ready, NULL, NULL, NULL, NULL);
	if (ready)
		return 0;
	bprintf("[SKD848] UBI not created, auto creating...\n");
	if (ubi_rebuild_region(SKD848_UBI0_START_BLK, UBI_PART_NR_BLKS,
	                       uem, sizeof(uem)) != 0) {
		bsnprintf(msg, sz, "%s", uem);
		return -1;
	}
	ubi_invalidate_cache();
	return 0;
}

int flash_raw_ubi_region(uint32_t start_blk, uint32_t nr_blks,
			 const uint8_t *ubi, size_t ubi_len,
			 char *msg_buf, size_t msg_sz)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	static uint8_t pg1[NAND_PAGE_SIZE];
	static uint64_t old_ec[UBI_PART_MAX_BLKS];
	static uint32_t old_seq_arr[UBI_PART_MAX_BLKS];
	static uint8_t ec_valid_arr[UBI_PART_MAX_BLKS];
	uint32_t i, good_blks = 0, need_pebs;
	uint32_t target_seq, wrote_peb = 0;

	if (ubi_len < 2U * NAND_BLOCK_SIZE || (ubi_len % NAND_BLOCK_SIZE) != 0) {
		bsnprintf(msg_buf, msg_sz, "无效的 UBI 镜像大小 (%u)", (unsigned)ubi_len);
		return -1;
	}
	if (be32_r(ubi) != UBI_EC_MAGIC) {
		bsnprintf(msg_buf, msg_sz, "缺少 UBI# 文件头标识");
		return -1;
	}

	ubi_region_init();
	(void)start_blk;
	nr_blks = g_ubi_nr_blks;
	target_seq = s_ubi_cache.active_seq ? s_ubi_cache.active_seq : UBI_DEFAULT_SEQ;
	need_pebs = (uint32_t)(ubi_len / NAND_BLOCK_SIZE);

	for (i = 0; i < nr_blks; i++) {
		uint32_t blk = ubi_phys_blk(i);
		uint64_t ec = 0;
		uint32_t seq = 0;

		old_ec[i] = 1;
		old_seq_arr[i] = 0;
		ec_valid_arr[i] = 0;
		if (is_part_block_bad(i))
			continue;
		good_blks++;
		if (nand_read_page(blk, 0, pg) == 0 && parse_ec_hdr(pg, &ec, &seq) == 0) {
			old_ec[i] = ec + 1ULL;
			old_seq_arr[i] = seq;
			ec_valid_arr[i] = 1;
		}
	}

	if (need_pebs + 16U > good_blks) {
		bsnprintf(msg_buf, msg_sz, "可用好块不足 (%u < %u)",
			  good_blks, need_pebs + 16U);
		return -1;
	}

	bprintf("[SKD848] Flashing %u UBI PEBs (seq=0x%08x, %u good / %u bad blocks)...\n",
		need_pebs, target_seq, good_blks, nr_blks - good_blks);

	{
		uint32_t cleared = 0;
	for (i = 0; i < nr_blks; i++) {
		uint32_t blk = ubi_phys_blk(i);
		uint64_t ec = old_ec[i];

		if (is_part_block_bad(i))
			continue;

		if (wrote_peb < need_pebs) {
			const uint8_t *peb_src = ubi + (size_t)wrote_peb * NAND_BLOCK_SIZE;
			uint32_t p;

			if (nand_erase_block(blk) != 0) {
				ubi_invalidate_cache();
				bsnprintf(msg_buf, msg_sz, "擦除物理块 %u 失败", blk);
				return -1;
			}

			build_clean_ec_page(pg, ec, target_seq);
			if (nand_write_page(blk, 0, pg) != 0) {
				ubi_invalidate_cache();
				bsnprintf(msg_buf, msg_sz, "写入 EC 头失败 (%u)", blk);
				return -1;
			}
			for (p = 1; p < NAND_PAGES_PER_BLK; p++) {
				const uint8_t *src_pg = peb_src + p * NAND_PAGE_SIZE;
				/* Write every page, including all-FF ones: a skipped page
				 * reads back as raw erase state which differs from a written
				 * FF page after ECC, and the earlier full-flash incident
				 * (verified-write, wrong-readback) confirmed we cannot rely
				 * on page-skip here. */
				if (nand_write_page(blk, p, src_pg) != 0) {
					ubi_invalidate_cache();
					bsnprintf(msg_buf, msg_sz, "写入数据失败 (%u:%u)", blk, p);
					return -1;
				}
			}
			if (nand_read_page(blk, 0, pg) != 0 || be32_r(pg) != UBI_EC_MAGIC) {
				ubi_invalidate_cache();
				bsnprintf(msg_buf, msg_sz, "回读校验失败 (%u)", blk);
				return -1;
			}
			/* Read back and byte-compare the whole PEB against the source:
			 * catching a bad write / ECC readback instead of trusting the
			 * write to have landed. */
			for (p = 1; p < NAND_PAGES_PER_BLK; p++) {
				const uint8_t *exp = peb_src + p * NAND_PAGE_SIZE;
				if (nand_read_page(blk, p, pg1) != 0) {
					ubi_invalidate_cache();
					bsnprintf(msg_buf, msg_sz, "回读失败 (%u:%u)", blk, p);
					return -1;
				}
				if (bw_memcmp(pg1, exp, NAND_PAGE_SIZE) != 0) {
					ubi_invalidate_cache();
					bsnprintf(msg_buf, msg_sz,
						  "回读数据不一致 (%u:%u)", blk, p);
					return -1;
				}
			}
			wrote_peb++;
			if ((wrote_peb % 16U) == 0 || wrote_peb == need_pebs)
				bprintf("[SKD848] Flash progress: %u / %u PEBs\n",
					wrote_peb, need_pebs);
		} else {
			/* Fast skip if tail block is already a clean empty PEB with matching seq */
			if (ec_valid_arr[i] && old_seq_arr[i] == target_seq &&
			    nand_read_page(blk, 1, pg1) == 0 && is_page_all_ff(pg1))
				continue;

			if (nand_erase_block(blk) != 0) {
				ubi_invalidate_cache();
				bsnprintf(msg_buf, msg_sz, "清理剩余块 %u 失败", blk);
				return -1;
			}
			build_clean_ec_page(pg, ec, target_seq);
			if (nand_write_page(blk, 0, pg) != 0) {
				ubi_invalidate_cache();
				bsnprintf(msg_buf, msg_sz, "写入空闲 EC 头失败 (%u)", blk);
				return -1;
			}
		}

		if (wrote_peb >= need_pebs) {
			cleared++;
			if ((cleared % 128U) == 0U)
				bprintf("[SKD848] Cleared %u / %u blocks\n",
				        cleared, nr_blks - need_pebs);
		}
		if (wrote_peb < need_pebs)
			web_job_progress("write", wrote_peb, need_pebs);
		else
			web_job_progress("erase", cleared, nr_blks - need_pebs);
	}
	}

	ubi_invalidate_cache();
	bprintf("[SKD848] UBI flash done (%u PEBs written)\n", wrote_peb);
	bsnprintf(msg_buf, msg_sz, "固件写入并校验完成");
	return 0;
}

static int flash_raw_ubi_to_part(const uint8_t *ubi, size_t ubi_len,
				 char *msg_buf, size_t msg_sz)
{
	ubi_region_init();
	return flash_raw_ubi_region(0, g_ubi_nr_blks,
				    ubi, ubi_len, msg_buf, msg_sz);
}

int mtd8_flash_image(const uint8_t *img, size_t img_len, char *msg_buf, size_t msg_sz)
{
	{
		char umsg[160];
		if (su_ensure_ubi(umsg, sizeof(umsg)) != 0) {
			bsnprintf(msg_buf, msg_sz, "自动创建 UBI 失败: %s", umsg);
			return -1;
		}
	}

	if (img_len >= 512 && be32_r(img) == UBI_EC_MAGIC) {
		return flash_raw_ubi_to_part(img, img_len, msg_buf, msg_sz);
	}
	if (img_len >= 1024 && bw_memcmp(img + 257, "ustar", 5) == 0) {
		uint8_t *synth = (uint8_t *)SYNTH_UBI_ADDR;
		size_t synth_len = 0;
		if (build_ubi_from_sysupgrade(img, img_len, synth, &synth_len,
					      msg_buf, msg_sz) != 0)
			return -1;
		return flash_raw_ubi_to_part(synth, synth_len, msg_buf, msg_sz);
	}
	bsnprintf(msg_buf, msg_sz, "不支持的固件格式（请上传 factory-ubi.bin 或 sysupgrade.bin）");
	return -1;
}

/* ---------- G7615 loader self-update (with 8 strict uImage safety checks) ---------- */
int ubi_list_volumes(struct ubi_vol_entry *out, int max)
{
	if (s_vol_cache_valid) {
		int k, m = s_vol_cache_n;
		if (m > max) m = max;
		for (k = 0; k < m; k++)
			out[k] = s_vol_cache[k];
		return m;
	}
	return ubi_list_volumes_scan(out, max);
}

static int ubi_list_volumes_scan(struct ubi_vol_entry *out, int max)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	static uint32_t vid_vol[UBI_PART_MAX_BLKS];
	static uint32_t vid_lnum[UBI_PART_MAX_BLKS];
	static uint8_t vid_valid[UBI_PART_MAX_BLKS];
	static uint8_t vtbl_buf[11 * NAND_PAGE_SIZE];
	uint32_t i, maxlnum[128];
	uint16_t vtbl_peb[2] = { 0xffff, 0xffff };
	uint64_t vtbl_sq[2] = { 0, 0 };
	int have_vtbl = 0, n = 0, v_ok = 0;

	if (max <= 0)
		return 0;

	ubi_region_init();
	for (i = 0; i < g_ubi_nr_blks; i++) {
		uint32_t blk = ubi_phys_blk(i);
		uint32_t vol_id, lnum, dsz, dcrc;
		uint8_t vt, cf;
		uint64_t sq;

		vid_valid[i] = 0;
		if (is_part_block_bad(i))
			continue;
		if (nand_read_page(blk, 1, pg) != 0)
			continue;
		if (parse_vid_hdr(pg, &vol_id, &lnum, &vt, &cf, &dsz, &dcrc, &sq) != 0)
			continue;
		vid_vol[i] = vol_id;
		vid_lnum[i] = lnum;
		vid_valid[i] = 1;
		if (vol_id == UBI_LAYOUT_VOL_ID && lnum < 2) {
			if (vtbl_peb[lnum] == 0xffff || sq >= vtbl_sq[lnum]) {
				vtbl_peb[lnum] = (uint16_t)blk;
				vtbl_sq[lnum] = sq;
				have_vtbl = 1;
			}
		}
	}
	if (!have_vtbl)
		return 0;

	for (i = 0; i < 2; i++) {
		uint32_t p;
		if (vtbl_peb[i] == 0xffff)
			continue;
		v_ok = 1;
		for (p = 0; p < 11; p++) {
			if (nand_read_page(vtbl_peb[i], 2 + p,
					   vtbl_buf + p * NAND_PAGE_SIZE) != 0) {
				v_ok = 0;
				break;
			}
		}
		if (v_ok)
			break;
	}
	if (!v_ok)
		return 0;

	bw_memset(maxlnum, 0, sizeof(maxlnum));
	for (i = 0; i < g_ubi_nr_blks; i++) {
		if (!vid_valid[i] || vid_vol[i] >= 128)
			continue;
		if (vid_lnum[i] + 1 > maxlnum[vid_vol[i]])
			maxlnum[vid_vol[i]] = vid_lnum[i] + 1;
	}
	for (i = 0; i < UBI_VTBL_RECS && n < max; i++) {
		const uint8_t *rec = vtbl_buf + i * UBI_VTBL_REC_SZ;
		uint32_t crc = be32_r(rec + 168);
		uint32_t res_pebs = be32_r(rec + 0);
		uint16_t nlen = be16_r(rec + 14);

		if (crc32_ubi_raw(0xffffffffU, rec, 168) != crc)
			continue;
		if (res_pebs == 0 || nlen == 0 || nlen > 63)
			continue;
		bw_memset(&out[n], 0, sizeof(out[n]));
		bw_memcpy(out[n].name, rec + 16, nlen);
		out[n].name[nlen] = 0;
		out[n].vol_id = i;
		out[n].reserved_pebs = res_pebs;
		out[n].dynamic = (rec[12] == UBI_VID_DYNAMIC);
		out[n].used_bytes = maxlnum[i] * UBI_LEB_SIZE;
		n++;
	}
	if (n > 0) {
		int k;
		s_vol_cache_n = n > 16 ? 16 : n;
		for (k = 0; k < s_vol_cache_n; k++)
			s_vol_cache[k] = out[k];
		s_vol_cache_valid = 1;
	}
	return n;
}

/* Read a whole UBI volume (by name) into dst; returns 0 on success. */
int ubi_read_volume(const char *name, uint8_t *dst, uint32_t max,
                    uint32_t *size_out)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	static uint16_t peb_of_lnum[UBI_PART_MAX_BLKS];
	struct ubi_vol_entry vols[16];
	int nv, i, target = -1;
	uint32_t v, l, lnum, lmax = 0, copied = 0;

	nv = ubi_list_volumes(vols, 16);
	for (i = 0; i < nv; i++)
		if (bw_strcmp(vols[i].name, name) == 0) { target = i; break; }
	if (target < 0)
		return -1;
	v = vols[target].vol_id;

	for (l = 0; l < UBI_PART_MAX_BLKS; l++)
		peb_of_lnum[l] = 0xffff;
	ubi_region_init();
	for (i = 0; i < g_ubi_nr_blks; i++) {
		uint32_t vol_id, lnum2, dsz, dcrc;
		uint8_t vt, cf;
		uint64_t sq;
		if (is_part_block_bad(i))
			continue;
		if (nand_read_page(ubi_phys_blk(i), 1, pg) != 0)
			continue;
		if (parse_vid_hdr(pg, &vol_id, &lnum2, &vt, &cf, &dsz, &dcrc, &sq) != 0)
			continue;
		if (vol_id != v || lnum2 >= UBI_PART_MAX_BLKS)
			continue;
		peb_of_lnum[lnum2] = (uint16_t)(ubi_phys_blk(i));
		if (lnum2 + 1 > lmax)
			lmax = lnum2 + 1;
	}
	if (lmax == 0)
		return -1;

	for (l = 0; l < lmax; l++) {
		uint32_t blk = peb_of_lnum[l];
		uint32_t p;
		if (blk == 0xffff) {
			bw_memset(dst + copied, 0xff, UBI_LEB_SIZE);
		} else {
			for (p = 0; p < NAND_PAGES_PER_BLK - 2; p++) {
				if (nand_read_page(blk, 2 + p,
						   dst + copied + p * NAND_PAGE_SIZE) != 0)
					bw_memset(dst + copied + p * NAND_PAGE_SIZE,
						  0xff, NAND_PAGE_SIZE);
			}
		}
		copied += UBI_LEB_SIZE;
		if (copied >= max)
			break;
	}
	if (size_out)
		*size_out = copied;
	return 0;
}

/* ---------- Dynamic sysupgrade: read firmware DTB, adapt to its layout ---------- */
static int su_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

struct su_part {
	char     label[32];
	uint32_t off;
	uint32_t size;
	int      ro;
	int      is_ubi;
};

#define SU_MAX_PARTS 24

/* Parse a DTB's /partitions node into a table. Returns count, or -1. */
int su_parse_parts(const uint8_t *dtb, uint32_t dtb_len,
                   struct su_part *out, int max)
{
	uint32_t off_dt, off_str, p, end;
	int depth = 0, in_part = 0, part_depth = 0, n = 0;
	struct su_part cur;

	if (dtb_len < 64 || su_be32(dtb) != FDT_MAGIC)
		return -1;
	off_dt = su_be32(dtb + 8);
	off_str = su_be32(dtb + 12);
	p = off_dt;
	end = dtb_len;

	while (p + 4 <= end) {
		uint32_t t = su_be32(dtb + p);
		if (t == FDT_END)
			break;
		if (t == FDT_BEGIN_NODE) {
			const char *nm = (const char *)dtb + p + 4;
			uint32_t nl = 0;
			while (p + 4 + nl < end && nm[nl]) nl++;
			if (!in_part && bw_strncmp(nm, "partition@", 10) == 0) {
				in_part = 1;
				part_depth = depth;
				bw_memset(&cur, 0, sizeof(cur));
			}
			depth++;
			p = (p + 4 + nl + 1 + 3) & ~3U;
		} else if (t == FDT_END_NODE) {
			depth--;
			if (in_part && depth == part_depth) {
				in_part = 0;
				if (cur.size && n < max)
					out[n++] = cur;
			}
			p += 4;
		} else if (t == FDT_PROP) {
			uint32_t plen = su_be32(dtb + p + 4);
			uint32_t noff = su_be32(dtb + p + 8);
			const uint8_t *val = dtb + p + 12;
			const char *pn = (const char *)dtb + off_str + noff;
			if (in_part) {
				if (bw_strcmp(pn, "label") == 0) {
					uint32_t k = plen < 31 ? plen : 31;
					bw_memcpy(cur.label, val, k);
					cur.label[k] = 0;
				} else if (bw_strcmp(pn, "compatible") == 0) {
					if (bw_strstr((const char *)val, "linux,ubi"))
						cur.is_ubi = 1;
				} else if (bw_strcmp(pn, "read-only") == 0) {
					cur.ro = 1;
				} else if (bw_strcmp(pn, "reg") == 0) {
					if (plen == 8) {
						cur.off = su_be32(val);
						cur.size = su_be32(val + 4);
					} else if (plen >= 16) {
						cur.off = su_be32(val + 4);
						cur.size = su_be32(val + 12);
					}
				}
			}
			p = (p + 12 + plen + 3) & ~3U;
		} else {
			p += 4;
		}
	}
	return n;
}

/* Scan a DTB's /partitions for the kernel slot and the fixed SG350H UBI
 * concat span (ubiconcat0 + ubiconcat1). */
int su_scan_dtb(const uint8_t *dtb, uint32_t dtb_len,
                uint32_t *kern_off, uint32_t *kern_size,
                uint32_t *ubi_off, uint32_t *ubi_size)
{
	struct su_part parts[SU_MAX_PARTS];
	int n = su_parse_parts(dtb, dtb_len, parts, SU_MAX_PARTS);
	int i, have_kern = 0;

	if (n <= 0)
		return -1;
	for (i = 0; i < n; i++) {
		if (bw_strcmp(parts[i].label, "kernel1") == 0 ||
		    bw_strcmp(parts[i].label, "kernel") == 0) {
			*kern_off = parts[i].off;
			*kern_size = parts[i].size;
			have_kern = 1;
		}
	}
	*ubi_off = SKD848_UBI0_START_BLK * NAND_BLOCK_SIZE;
	*ubi_size = UBI_PART_NR_BLKS * NAND_BLOCK_SIZE;
	return have_kern ? 0 : -1;
}

static int skd848_phys_writable(uint32_t off, uint32_t size)
{
	struct { uint32_t o, s; } r[] = {
		{ 0x00200000U, 0x00200000U }, /* loader slot (kernel0 front 2M, ZTE slot) */
		{ 0x00400000U, 0x01e00000U }, /* ubiconcat0 (after loader slot) */
		{ 0x02200000U, 0x02000000U }, /* kernel1 (WRT core) */
		{ 0x04c00000U, 0x00c00000U }, /* ubiconcat1a (usercfg + middleware) */
		{ 0x05c00000U, 0x0a000000U }, /* ubiconcat1b (phoneapp..plugin_data) */
	};
	uint32_t i;
	if (!size || off > 0xffffffffU - size)
		return 0;
	/* UBI concat span = ubiconcat0 + ubiconcat1a + ubiconcat1b (the logical
	 * UBI device spans all three; ubi_phys_blk() skips wlan @0x5800000). */
	if (off == 0x00400000U && size == 0x0ca00000U)
		return 1;
	for (i = 0; i < sizeof(r) / sizeof(r[0]); i++)
		if (off >= r[i].o && off + size <= r[i].o + r[i].s)
			return 1;
	return 0;
}

/* FLASH GATE (red line): fixed SG350H writable ranges + DTB read-only check. */
int su_gate_range(const uint8_t *dtb, uint32_t dtb_len,
                  uint32_t off, uint32_t size, char *msg, size_t msg_sz)
{
	struct su_part parts[SU_MAX_PARTS];
	int n = su_parse_parts(dtb, dtb_len, parts, SU_MAX_PARTS);
	int i;
	uint32_t end;

	if (size == 0 || off > 0xffffffffU - size) {
		bsnprintf(msg, msg_sz, "门控: 写入范围无效");
		return -1;
	}
	if (!skd848_phys_writable(off, size)) {
		bsnprintf(msg, msg_sz,
		          "门控: 目标 0x%x+0x%x 不在 SKD848 可写区 (kernel1/ubiconcat0/ubiconcat1/loader)，拒绝写入",
		          off, size);
		return -1;
	}
	end = off + size;
	if (n > 0) {
		for (i = 0; i < n; i++) {
			uint32_t ps = parts[i].off, pe = parts[i].off + parts[i].size;
			if (parts[i].ro && off < pe && end > ps) {
				bsnprintf(msg, msg_sz,
				          "门控: 目标 0x%x+0x%x 触碰只读分区 %s，拒绝写入",
				          off, size, parts[i].label);
				return -1;
			}
		}
	} else {
		/* Current kernel DTB may be missing during first install: the
		 * fixed whitelist above already enforces the red line. */
	}
	return 0;
}

static int su_flash_raw(uint32_t start_blk, uint32_t max_blks,
                        const uint8_t *img, uint32_t len,
                        char *msg, size_t sz)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t need = (len + NAND_BLOCK_SIZE - 1) / NAND_BLOCK_SIZE;
	uint32_t b, done = 0;

	if (need > max_blks) {
		bsnprintf(msg, sz, "镜像过大 (%u 块 > %u 块)", need, max_blks);
		return -1;
	}
	for (b = 0; b < max_blks && done < need; b++) {
		uint32_t blk = start_blk + b;
		uint32_t p;
		web_job_progress("write", done, need);
		if (nand_block_is_bad(blk))
			continue;
		if (nand_erase_block(blk) != 0) {
			bsnprintf(msg, sz, "擦除 %u 失败", blk);
			return -1;
		}
		for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
			uint32_t off = (done * NAND_PAGES_PER_BLK + p) * NAND_PAGE_SIZE;
			bw_memset(pg, 0xff, NAND_PAGE_SIZE);
			if (off < len) {
				uint32_t n = NAND_PAGE_SIZE;
				if (n > len - off) n = len - off;
				bw_memcpy(pg, img + off, n);
			}
			if (nand_write_page(blk, p, pg) != 0) {
				bsnprintf(msg, sz, "写入 %u:%u 失败", blk, p);
				return -1;
			}
		}
		done++;
	}
	if (done < need) {
		bsnprintf(msg, sz, "好块不足 (%u < %u)", done, need);
		return -1;
	}
	return 0;
}

int flash_sysupgrade_dynamic(const uint8_t *tar, size_t tar_len,
                             char *msg_buf, size_t msg_sz)
{
	const uint8_t *kern_ptr = NULL, *root_ptr = NULL;
	const uint8_t *fit;
	size_t kern_len = 0, root_len = 0, pos = 0;
	uint32_t k_off = 0, k_size = 0, u_off = 0, u_size = 0;
	uint32_t fdt_off = 0, fdt_len = 0;
	uint32_t r_pebs, total_pebs, i, peb_idx = 0;
	uint32_t img_seq = UBI_DEFAULT_SEQ;
	static uint8_t vtbl_data[UBI_VTBL_RECS * UBI_VTBL_REC_SZ];
	uint8_t *out_ubi;
	size_t out_len = 0;
	static const uint8_t slot_magic[16] = {
		0x99,0x99,0x99,0x99,0x44,0x44,0x44,0x44,
		0x55,0x55,0x55,0x55,0xaa,0xaa,0xaa,0xaa,
	};

	while (pos + 512 <= tar_len) {
		const uint8_t *hdr = tar + pos;
		uint64_t fsz = 0;
		size_t adv;
		int all_zero = 1;
		for (i = 0; i < 512; i++)
			if (hdr[i]) { all_zero = 0; break; }
		if (all_zero) break;
		if (bw_memcmp(hdr + 257, "ustar", 5) != 0) {
			bsnprintf(msg_buf, msg_sz, "sysupgrade 格式无效");
			return -1;
		}
		parse_octal(hdr + 124, 12, &fsz);
		pos += 512;
		if (fsz > tar_len - pos) {
			bsnprintf(msg_buf, msg_sz, "sysupgrade 不完整");
			return -1;
		}
		if (hdr[156] == '0' || hdr[156] == '\0') {
			char name[104];
			bw_memcpy(name, hdr, 100);
			name[100] = 0;
			if (tar_ends_with(name, "/kernel")) {
				kern_ptr = tar + pos; kern_len = (size_t)fsz;
			} else if (tar_ends_with(name, "/root")) {
				root_ptr = tar + pos; root_len = (size_t)fsz;
			}
		}
		adv = ((size_t)fsz + 511U) & ~511U;
		pos += adv;
	}
	if (!kern_ptr || !root_ptr || kern_len < 0x200 || root_len < 4096) {
		bsnprintf(msg_buf, msg_sz, "固件包缺少 kernel 或 root");
		return -1;
	}
	if (bw_memcmp(kern_ptr, slot_magic, sizeof(slot_magic)) != 0 ||
	    be32_r(kern_ptr + 0x1e0) != FDT_MAGIC) {
		bsnprintf(msg_buf, msg_sz, "kernel 不是 SKD848 ZTE slot FIT");
		return -1;
	}
	{
		uint32_t fit_size = le32_r(kern_ptr + 0x58);
		uint32_t fit_crc = le32_r(kern_ptr + 0x60);
		if (le32_r(kern_ptr + 0x5c) != 0x1e0U ||
		    fit_size < 0x100U || fit_size > kern_len - 0x1e0U ||
		    crc32_ieee(kern_ptr + 0x1e0, fit_size) != fit_crc) {
			bprintf("[SU] slot fail: 0x5c=0x%x fit_size=%u kern_len=%u fit_crc=0x%08x calc=0x%08x\n",
			        le32_r(kern_ptr + 0x5c), fit_size, (unsigned)kern_len,
			        fit_crc, crc32_ieee(kern_ptr + 0x1e0,
			            fit_size <= kern_len - 0x1e0U ? fit_size : (uint32_t)(kern_len - 0x1e0U)));
			bsnprintf(msg_buf, msg_sz, "kernel slot 头 CRC/长度校验失败");
			return -1;
		}
	}
	fit = kern_ptr + 0x1e0;
	if (fit_extract_fdt(fit, (uint32_t)kern_len - 0x1e0U, &fdt_off, &fdt_len) != 0) {
		bsnprintf(msg_buf, msg_sz, "kernel FIT 无 fdt");
		return -1;
	}
	if (su_scan_dtb(fit + fdt_off, fdt_len, &k_off, &k_size,
	                &u_off, &u_size) != 0) {
		bsnprintf(msg_buf, msg_sz, "固件 DTB 无 kernel1 分区");
		return -1;
	}
	bprintf("[SU] DTB: kernel1@0x%x(0x%x) ubi@0x%x(0x%x)\n",
	        k_off, k_size, u_off, u_size);
	if (su_gate_range(fit + fdt_off, fdt_len, k_off, k_size,
	                  msg_buf, msg_sz) != 0)
		return -1;
	if (kern_len > k_size) {
		bsnprintf(msg_buf, msg_sz, "kernel 超出分区");
		return -1;
	}
	{
		char umsg[160];
		if (su_ensure_ubi(umsg, sizeof(umsg)) != 0) {
			bsnprintf(msg_buf, msg_sz, "自动创建 UBI 失败: %s", umsg);
			return -1;
		}
	}
	if (su_flash_raw(k_off / NAND_BLOCK_SIZE, k_size / NAND_BLOCK_SIZE,
	                 kern_ptr, (uint32_t)kern_len, msg_buf, msg_sz) != 0)
		return -1;
	bprintf("[SU] kernel written to 0x%x (%u bytes)\n", k_off, (unsigned)kern_len);

	r_pebs = (uint32_t)((root_len + UBI_LEB_SIZE - 1U) / UBI_LEB_SIZE);
	total_pebs = 2U + r_pebs;
	out_ubi = (uint8_t *)SYNTH_UBI_ADDR;
	if ((size_t)total_pebs * NAND_BLOCK_SIZE > SYNTH_UBI_MAX_SIZE) {
		bsnprintf(msg_buf, msg_sz, "UBI 超出内存");
		return -1;
	}
	if (total_pebs + 16U > g_ubi_nr_blks) {
		bsnprintf(msg_buf, msg_sz, "rootfs 超出 UBI 容量");
		return -1;
	}
	for (i = 0; i < UBI_VTBL_RECS; i++)
		build_vtbl_rec(vtbl_data + i * UBI_VTBL_REC_SZ, 0, NULL, 0);
	build_vtbl_rec(vtbl_data + 0 * UBI_VTBL_REC_SZ, r_pebs, "rootfs", 0x00);
	build_vtbl_rec(vtbl_data + 1 * UBI_VTBL_REC_SZ, 9U, "rootfs_data", UBI_VTBL_AUTORESIZE);
	for (i = 0; i < 2; i++) {
		uint8_t *peb = out_ubi + (size_t)peb_idx * NAND_BLOCK_SIZE;
		bw_memset(peb, 0xff, NAND_BLOCK_SIZE);
		build_clean_ec_page(peb, 0, img_seq);
		build_vid_page(peb + NAND_PAGE_SIZE, UBI_LAYOUT_VOL_ID, i);
		bw_memcpy(peb + 2U * NAND_PAGE_SIZE, vtbl_data, sizeof(vtbl_data));
		peb_idx++;
	}
	for (i = 0; i < r_pebs; i++) {
		uint8_t *peb = out_ubi + (size_t)peb_idx * NAND_BLOCK_SIZE;
		size_t off = (size_t)i * UBI_LEB_SIZE;
		size_t cp = root_len - off;
		if (cp > UBI_LEB_SIZE) cp = UBI_LEB_SIZE;
		bw_memset(peb, 0xff, NAND_BLOCK_SIZE);
		build_clean_ec_page(peb, 0, img_seq);
		build_vid_page(peb + NAND_PAGE_SIZE, 0U, i);
		bw_memcpy(peb + 2U * NAND_PAGE_SIZE, root_ptr + off, cp);
		peb_idx++;
	}
	out_len = (size_t)total_pebs * NAND_BLOCK_SIZE;
	if (flash_raw_ubi_region(0, g_ubi_nr_blks,
	                         out_ubi, out_len, msg_buf, msg_sz) != 0)
		return -1;
	bsnprintf(msg_buf, msg_sz, "sysupgrade 写入完成");
	return 0;
}

int mtd_restore_partition(uint32_t mtd_idx, const uint8_t *img, size_t img_len,
                          char *msg_buf, size_t msg_sz)
{
	uint32_t cnt = 0;
	const struct mtd_info_entry *tbl = get_mtd_table(&cnt);
	uint32_t start_blk, nr_blks, need_blks, b, done = 0;
	static uint8_t pg[NAND_PAGE_SIZE];

	if (mtd_idx >= cnt) {
		bsnprintf(msg_buf, msg_sz, "没有分区");
		return -1;
	}
	if (img_len > tbl[mtd_idx].size) {
		bsnprintf(msg_buf, msg_sz, "镜像超过分区大小");
		return -1;
	}
	start_blk = tbl[mtd_idx].offset / NAND_BLOCK_SIZE;
	nr_blks = tbl[mtd_idx].size / NAND_BLOCK_SIZE;
	need_blks = (uint32_t)((img_len + NAND_BLOCK_SIZE - 1) / NAND_BLOCK_SIZE);
	for (b = 0; b < nr_blks && done < need_blks; b++) {
		uint32_t blk = start_blk + b, p;
		if (nand_block_is_bad(blk))
			continue;
		if (nand_erase_block(blk) != 0) {
			bsnprintf(msg_buf, msg_sz, "擦除 %u 失败", blk);
			return -1;
		}
		for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
			uint32_t off = (done * NAND_PAGES_PER_BLK + p) * NAND_PAGE_SIZE;
			bw_memset(pg, 0xff, NAND_PAGE_SIZE);
			if (off < img_len) {
				uint32_t n = NAND_PAGE_SIZE;
				if (n > img_len - off) n = img_len - off;
				bw_memcpy(pg, img + off, n);
			}
			if (nand_write_page(blk, p, pg) != 0) {
				bsnprintf(msg_buf, msg_sz, "写入 %u:%u 失败", blk, p);
				return -1;
			}
		}
		done++;
		web_job_progress("write", done, need_blks);
	}
	if (done < need_blks) {
		bsnprintf(msg_buf, msg_sz, "好块不足");
		return -1;
	}
	ubi_invalidate_cache();
	bsnprintf(msg_buf, msg_sz, "%s 还原完成 (%u 字节)", tbl[mtd_idx].name, (unsigned)img_len);
	return 0;
}

/* Full-flash restore follows the old U-Boot framework rule: preserve ONLY
 * mtd1 boot (0x0..0x200000, OEM U-Boot) and write every other region back
 * verbatim in address order (kernel0, others,
 * kernel1, parameter tags, UBI spans, calibration), bypassing the
 * per-partition whitelist via nand_restore_raw().
 * Streaming: called per uploaded 1 MiB chunk (WEB_CHUNK = 8 NAND blocks). */
#define SKD848_RESTORE_SKIP 0x00200000U

int restore_full_chunk(uint32_t off, const uint8_t *buf, uint32_t len,
                       char *msg, size_t msg_sz)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t nb, b, p;
	int rc = 0;
	uint64_t t_begin = get_time_ms();

	if ((off % NAND_BLOCK_SIZE) || (len % NAND_BLOCK_SIZE)) {
		bsnprintf(msg, msg_sz, "整片恢复: 块对齐错误 off=0x%x len=0x%x", off, len);
		return -1;
	}
	nb = len / NAND_BLOCK_SIZE;
	nand_restore_raw(1);
	for (b = 0; b < nb; b++) {
		uint32_t blk = off / NAND_BLOCK_SIZE + b;
		uint32_t boff = blk * NAND_BLOCK_SIZE;
		if (blk >= NAND_TOTAL_BLOCKS) { rc = -1; break; }
		/* Preserve OEM U-Boot + env (mtd1 0x0..0x200000) as-is: the vendor
		 * U-Boot repairs its own env, we never write it. */
		if (boff < SKD848_RESTORE_SKIP)
			continue;
		if (nand_block_is_bad(blk))
			continue;
		if (nand_erase_block(blk) != 0) {
			bsnprintf(msg, msg_sz, "整片恢复: 擦除物理块 %u 失败", blk);
			rc = -1;
			break;
		}
		nand_pump_service();
		for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
			const uint8_t *src = buf + b * NAND_BLOCK_SIZE + p * NAND_PAGE_SIZE;
			/* Full restore must write every page including all-FF so the
			 * vendor U-Boot full-region CRC sees exact backup bytes. */
			bw_memcpy(pg, src, NAND_PAGE_SIZE);
			if (nand_write_page(blk, p, pg) != 0) {
				bsnprintf(msg, msg_sz, "整片恢复: 写入 %u:%u 失败", blk, p);
				rc = -1;
				break;
			}
			if ((p & 0x7U) == 0U)
				nand_pump_service();
		}
		if (rc)
			break;
	}
	nand_restore_raw(0);
	web_job_progress("write", off + len, board_get()->flash_size);
	bprintf("[RESTORE] off=0x%x len=%u rc=%d %lums\n",
	        off, len, rc, (unsigned long)(get_time_ms() - t_begin));
	return rc;
}

int restore_full_selective(const uint8_t *img, size_t img_len,
                           const uint8_t *dtb, uint32_t dtb_len,
                           char *msg, size_t msg_sz)
{
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t blk, written = 0, skipped = 0, p;
	(void)dtb; (void)dtb_len;

	if (img_len != board_get()->flash_size) {
		bsnprintf(msg, msg_sz,
		          "整片恢复: 备份大小 %u 与 Flash 容量 %u 不一致",
		          (unsigned)img_len, board_get()->flash_size);
		return -1;
	}
	nand_restore_raw(1);
	for (blk = 0; blk < NAND_TOTAL_BLOCKS; blk++) {
		uint32_t off = blk * NAND_BLOCK_SIZE;
		if (off < SKD848_RESTORE_SKIP || nand_block_is_bad(blk)) {
			skipped++;
			continue;
		}
		if (nand_erase_block(blk) != 0) {
			nand_restore_raw(0);
			bsnprintf(msg, msg_sz, "整片恢复: 擦除物理块 %u 失败", blk);
			return -1;
		}
		for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
			const uint8_t *src = img + (size_t)off + (size_t)p * NAND_PAGE_SIZE;
			if (!is_page_all_ff(src)) {
				bw_memcpy(pg, src, NAND_PAGE_SIZE);
				if (nand_write_page(blk, p, pg) != 0) {
					nand_restore_raw(0);
					bsnprintf(msg, msg_sz,
					          "整片恢复: 写入 %u:%u 失败", blk, p);
					return -1;
				}
			}
		}
		written++;
	}
	nand_restore_raw(0);
	ubi_invalidate_cache();
	bsnprintf(msg, msg_sz,
	          "整片恢复完成: 回写 %u 块（保留 mtd1），跳过 %u 块",
	          written, skipped);
	return 0;
}
