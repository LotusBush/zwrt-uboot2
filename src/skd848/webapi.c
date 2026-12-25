/* SPDX-License-Identifier: GPL-2.0 */
/* Web recovery API — implements the original zx27913x-uboot2 failsafe
 * protocol (v3) so the original page.html works on this standalone server. */
#include "hw.h"
#include "board.h"
#include "webapi.h"
#include "flash.h"
#include "fit.h"
#include "page_data.h"
#include <stdarg.h>

#define WEB_PROTOCOL   3
#define WEB_CHUNK      (1024U * 1024U)
#define WEB_STAGE_ADDR 0x82000000UL /* 256MiB staging: 0x82000000..0x92000000, clear of PP arena+loader+UPLOAD_BUF */
#define WEB_STAGE_MAX  (64UL * 1024 * 1024)
#define WEB_CHUNK_ADDR UPLOAD_BUF_ADDR

/* ---- state ---- */
enum { JOB_IDLE, JOB_QUEUED, JOB_RUNNING, JOB_DONE };
static const char *const job_state_names[] = {"idle", "queued", "running", "done"};
static struct {
	uint32_t id;
	char op[24];
	int state, code;
	char error[192];
	char phase[16];
	uint32_t done, total;
} g_job;
static uint32_t g_job_ids;
/* Async job queue: 1 = write-commit (do_commit), 2 = ubi-rebuild. */
static int g_async_kind;
/* UBI status hint to avoid scanning 1672 blocks while a job runs / pumps. */
static int g_ubi_hint_ready;
static uint64_t g_ubi_hint_until_ms;
static char g_status_json[8192];
static char g_log_json[8192];

enum { WS_NONE, WS_OPEN, WS_FAILED, WS_DONE };
static const char *const ws_state_names[] = {"none", "open", "failed", "done"};
static struct {
	uint32_t id;
	char op[16];
	char target[64];
	int state;
	uint32_t size, next, chunk;
	char error[128];
} g_w;
static uint32_t g_w_ids;

enum { BK_NONE, BK_READY, BK_STREAMING };
static struct {
	uint32_t id;
	int state;
	char name[64];
	uint32_t size, sent;
	int mtd_idx;
	uint64_t touched;
} g_b;
static uint32_t g_b_ids;

static char g_log[8192];
static uint32_t g_log_len, g_log_gen;

static void log_reset(void) { g_log_len = 0; g_log_gen++; g_log[0] = 0; }
static void log_add(const char *s)
{
	uint32_t n = bw_strlen(s);
	if (g_log_len + n + 1 >= sizeof(g_log))
		n = (uint32_t)(sizeof(g_log) - 1 - g_log_len);
	if (n) {
		bw_memcpy(g_log + g_log_len, s, n);
		g_log_len += n;
		g_log[g_log_len] = 0;
	}
}

void web_log_add(const char *s) { log_add(s); }

static void job_done(int code, const char *err)
{
	g_job.state = JOB_DONE;
	g_job.code = code;
	if (err) {
		uint32_t n = bw_strlen(err);
		if (n > sizeof(g_job.error) - 1) n = sizeof(g_job.error) - 1;
		bw_memcpy(g_job.error, err, n);
		g_job.error[n] = 0;
	} else {
		g_job.error[0] = 0;
	}
}

static uint32_t job_new(const char *op)
{
	bw_memset(&g_job, 0, sizeof(g_job));
	g_job.id = ++g_job_ids;
	{
		uint32_t n = bw_strlen(op);
		if (n > sizeof(g_job.op) - 1) n = sizeof(g_job.op) - 1;
		bw_memcpy(g_job.op, op, n);
		g_job.op[n] = 0;
	}
	g_job.state = JOB_QUEUED;
	return g_job.id;
}


static const char *my_strchr(const char *s, int c)
{
	while (*s) { if (*s == (char)c) return s; s++; }
	return (c == 0) ? s : NULL;
}
static const char *my_strstr(const char *h, const char *n)
{
	uint32_t nl = bw_strlen(n);
	if (!nl) return h;
	while (*h) {
		if (bw_strncmp(h, n, nl) == 0) return h;
		h++;
	}
	return NULL;
}

/* ---- tiny JSON field extraction ---- */
static const char *find_json_key(const char *s, const char *key)
{
	char pat[64];
	uint32_t i = 0, k = 0;
	while (key[k] && k < 60) { pat[i++] = key[k++]; }
	pat[i] = 0;
	{
		const char *p = s;
		while ((p = my_strstr(p, pat)) != NULL) {
			const char *q = p + i;
			while (*q == ' ' || *q == '\t') q++;
			if (*q == '"') return p;
			p += i;
		}
	}
	return NULL;
}

static int json_get_str(const char *json, const char *key, char *out, int outsz)
{
	const char *p = find_json_key(json, key);
	const char *q;
	int n = 0;
	if (!p) return -1;
	p = my_strchr(p, ':');
	if (!p) return -1;
	p++;
	while (*p == ' ' || *p == '\t') p++;
	if (*p != '"') return -1;
	p++;
	while (*p && *p != '"' && n < outsz - 1) out[n++] = *p++;
	out[n] = 0;
	return 0;
}

static int json_get_u32(const char *json, const char *key, uint32_t *out)
{
	const char *p = find_json_key(json, key);
	uint32_t v = 0;
	if (!p) return -1;
	p = my_strchr(p, ':');
	if (!p) return -1;
	p++;
	while (*p == ' ' || *p == '\t') p++;
	if (*p < '0' || *p > '9') return -1;
	while (*p >= '0' && *p <= '9') { v = v * 10 + (uint32_t)(*p - '0'); p++; }
	*out = v;
	return 0;
}

/* ---- query helper ---- */
static int query_u32(const char *path, const char *name, uint32_t *out)
{
	const char *q = my_strchr(path, '?');
	char pat[32];
	uint32_t i = 0;
	while (name[i] && i < 28) { pat[i] = name[i]; i++; }
	pat[i] = '='; pat[i + 1] = 0;
	if (!q) return -1;
	q = my_strstr(q, pat);
	if (!q) return -1;
	q += i + 1;
	{
		uint32_t v = 0;
		int any = 0;
		while (*q >= '0' && *q <= '9') { v = v * 10 + (uint32_t)(*q - '0'); q++; any = 1; }
		if (!any) return -1;
		*out = v;
		return 0;
	}
}

/* ---- JSON output builder ---- */
struct jb { char *b; uint32_t cap, len; };
static void jb_printf(struct jb *j, const char *fmt, ...)
{
	va_list ap;
	int n;
	if (j->len >= j->cap) return;
	va_start(ap, fmt);
	n = bvsnprintf(j->b + j->len, j->cap - j->len, fmt, ap);
	va_end(ap);
	if (n > 0) {
		j->len += (uint32_t)n;
		if (j->len >= j->cap) j->len = j->cap - 1;
	}
}
static void jb_str(struct jb *j, const char *s)
{
	char esc[2];
	if (!s) s = "";
	jb_printf(j, "\"");
	while (*s) {
		if (*s == '"' || *s == '\\') {
			esc[0] = '\\'; esc[1] = *s; esc[2] = 0;
			jb_printf(j, "%s", esc);
		} else if (*s == '\n') {
			jb_printf(j, "\\n");
		} else if (*s == '\r') {
			jb_printf(j, "\\r");
		} else {
			esc[0] = *s; esc[1] = 0;
			jb_printf(j, "%s", esc);
		}
		s++;
	}
	jb_printf(j, "\"");
}

static char g_json[16384];
static void backup_poll(void);

/* ---- firmware DTB + FLASH GATE ---- */
static uint32_t wbe32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t wle32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* Load the DTB of the currently installed kernel FIT (probe kernel slots). */
int load_current_dtb(uint8_t *dtb, uint32_t max, uint32_t *dtb_len)
{
	const struct loader_board *bd = board_get();
	uint8_t *fit = (uint8_t *)0x88000000UL;
	int i;

	for (i = 0; i < bd->nr_kern_slots; i++) {
		uint32_t o = bd->kern_slots[i];
		uint32_t hdr = bd->fit_hdr_off;
		uint32_t total, pg, npg, bytes;
		if (nand_read_page(o / NAND_BLOCK_SIZE, 0, fit) != 0)
			continue;
		if (wbe32(fit + hdr) != 0xd00dfeedU)
			continue;
		total = wbe32(fit + hdr + 4);
		if (total < 64 || total + hdr > bd->kern_slot_size[i])
			continue;
		bytes = total + hdr;
		npg = (bytes + NAND_PAGE_SIZE - 1) / NAND_PAGE_SIZE;
		for (pg = 1; pg < npg; pg++) {
			if (nand_read_page(o / NAND_BLOCK_SIZE + pg / NAND_PAGES_PER_BLK,
			                   pg % NAND_PAGES_PER_BLK,
			                   fit + pg * NAND_PAGE_SIZE) != 0)
				break;
		}
		if (pg < npg)
			continue;
		{
			uint32_t fo = 0, fl = 0;
			if (fit_extract_fdt(fit + hdr, total, &fo, &fl) != 0)
				continue;
			if (fl > max)
				fl = max;
			bw_memcpy(dtb, fit + hdr + fo, fl);
			*dtb_len = fl;
			return 0;
		}
	}
	return -1;
}

/* FLASH GATE (red line): only ranges inside non-read-only DTB partitions may
 * be written. Fail closed if DTB cannot be parsed. */
static int gate_current(uint32_t off, uint32_t size, char *msg, size_t msg_sz)
{
	static uint8_t dtb[0x8000];
	uint32_t dl = 0;

	if (load_current_dtb(dtb, sizeof(dtb), &dl) != 0) {
		bsnprintf(msg, msg_sz, "门控: 读不到当前固件 DTB，拒绝写入");
		return -1;
	}
	return su_gate_range(dtb, dl, off, size, msg, msg_sz);
}

/* ---- storage helpers ---- */
static int mtd_index_by_name(const char *name)
{
	uint32_t cnt = 0, i;
	const struct mtd_info_entry *t = get_mtd_table(&cnt);
	for (i = 0; i < cnt; i++)
		if (bw_strcmp(t[i].name, name) == 0) return (int)i;
	return -1;
}

/* Write loader image to the loader slot (block aligned, skip bad blocks). */
/* Validate a ZTE slot image (0x1e0 vendor header + FIT) as used by zxboot. */
static int validate_skd848_slot(const uint8_t *p, uint32_t len)
{
	static const uint8_t magic[16] = {
		0x99, 0x99, 0x99, 0x99, 0x44, 0x44, 0x44, 0x44,
		0x55, 0x55, 0x55, 0x55, 0xaa, 0xaa, 0xaa, 0xaa,
	};
	uint32_t fit_total, fit_size, fit_crc, hdr_size;

	if (len < SKD848_ZTE_SLOT_HDR + 0x100)
		return -1;
	if (bw_memcmp(p, magic, 16) != 0)
		return -1;
	hdr_size = wle32(p + 0x5c);
	fit_total = wle32(p + 0x54);
	fit_size = wle32(p + 0x58);
	fit_crc = wle32(p + 0x60);
	if (hdr_size != SKD848_ZTE_SLOT_HDR || fit_total > len ||
	    fit_size > len - SKD848_ZTE_SLOT_HDR || fit_size == 0)
		return -1;
	if (crc32_ieee(p + 0x14, 0x118 - 0x14) != wle32(p + 0x118))
		return -1;
	if (wbe32(p + SKD848_ZTE_SLOT_HDR) != 0xd00dfeedU)
		return -1;
	if (crc32_ieee(p + SKD848_ZTE_SLOT_HDR, fit_size) != fit_crc)
		return -1;
	return 0;
}

static int validate_legacy_uimage(const uint8_t *p, uint32_t len)
{
	if (len < 64 || p[0] != 0x27 || p[1] != 0x05 || p[2] != 0x19 || p[3] != 0x56)
		return -1;
	if (wbe32(p + 12) == 0 || 64U + wbe32(p + 12) > len)
		return -1;
	return 0;
}

static int flash_loader(const uint8_t *img, uint32_t len)
{
	const struct loader_board *bd = board_get();
	uint32_t blk = bd->loader_phys / NAND_BLOCK_SIZE;
	uint32_t max_blk = bd->loader_max / NAND_BLOCK_SIZE;
	uint32_t nblk = (len + NAND_BLOCK_SIZE - 1) / NAND_BLOCK_SIZE;
	static uint8_t pg[NAND_PAGE_SIZE];
	uint32_t b, p, off;

	if (len < 64 || len > bd->loader_max)
		return -1;
	/* Erase the whole loader slot so no stale bytes from a previous image remain */
	for (b = 0; b < max_blk; b++) {
		if (nand_block_is_bad(blk + b))
			return -2;
		if (nand_erase_block(blk + b) != 0)
			return -3;
	}
	for (b = 0; b < nblk; b++) {
		for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
			off = (b * NAND_PAGES_PER_BLK + p) * NAND_PAGE_SIZE;
			bw_memset(pg, 0xff, NAND_PAGE_SIZE);
			if (off < len) {
				uint32_t n = NAND_PAGE_SIZE;
				if (n > len - off) n = len - off;
				bw_memcpy(pg, img + off, n);
			}
			if (nand_write_page(blk + b, p, pg) != 0)
				return -4;
		}
	}
	/* Read back and verify what actually landed in NAND. */
	{
		static uint8_t rb[NAND_PAGE_SIZE];
		for (b = 0; b < nblk; b++) {
			for (p = 0; p < NAND_PAGES_PER_BLK; p++) {
				off = (b * NAND_PAGES_PER_BLK + p) * NAND_PAGE_SIZE;
				bw_memset(pg, 0xff, NAND_PAGE_SIZE);
				if (off < len) {
					uint32_t n = NAND_PAGE_SIZE;
					if (n > len - off) n = len - off;
					bw_memcpy(pg, img + off, n);
				}
				if (nand_read_page(blk + b, p, rb) != 0)
					return -5;
				if (bw_memcmp(rb, pg, NAND_PAGE_SIZE) != 0) {
					bprintf("[LOADER] readback mismatch blk=%u pg=%u\n",
					        blk + b, p);
					return -5;
				}
			}
		}
	}
	return 0;
}

static char g_commit_msg[160];

static int do_commit(void)
{
	char msg[160];
	int rc = 0;
	msg[0] = 0;

	if (bw_strcmp(g_w.op, "uboot") == 0) {
		const struct loader_board *bd = board_get();
		if (bd->loader_zte_slot) {
			if (validate_skd848_slot((const uint8_t *)WEB_STAGE_ADDR, g_w.size) != 0) {
				const uint8_t *p = (const uint8_t *)WEB_STAGE_ADDR;
				bsnprintf(msg, sizeof(msg),
				          "镜像格式错误：需 ZTE slot (magic=%02x%02x%02x%02x hdr=%08x tot=%u len=%u fit=%u hcrc=%08x/%08x)",
				          p[0], p[1], p[2], p[3],
				          wle32(p + 0x5c), wle32(p + 0x54), g_w.size,
				          wle32(p + 0x58), wle32(p + 0x118),
				          crc32_ieee(p + 0x14, 0x118 - 0x14));
				bsnprintf(g_commit_msg, sizeof(g_commit_msg), "%s", msg);
				return -1;
			}
		} else if (validate_legacy_uimage((const uint8_t *)WEB_STAGE_ADDR, g_w.size) != 0) {
			bsnprintf(msg, sizeof(msg), "镜像格式错误：需要 U-Boot legacy uImage");
			bsnprintf(g_commit_msg, sizeof(g_commit_msg), "%s", msg);
			return -1;
		}
		rc = flash_loader((const uint8_t *)WEB_STAGE_ADDR, g_w.size);
		if (rc) {
			bsnprintf(msg, sizeof(msg), "写 loader 失败 (%d)", rc);
		} else if (bd->loader_zte_slot) {
			bsnprintf(msg, sizeof(msg),
			          "loader 已写入 kernel0 前 2 MiB（ZTE slot，%u 字节），重启后由原厂 zxboot 引导",
			          g_w.size);
		} else {
			bsnprintf(msg, sizeof(msg), "loader 已写入 (%u 字节)，重启生效", g_w.size);
		}
	} else if (bw_strcmp(g_w.op, "sysupgrade") == 0) {
		rc = flash_sysupgrade_dynamic((const uint8_t *)WEB_STAGE_ADDR, g_w.size,
		                              msg, sizeof(msg));
	} else if (bw_strcmp(g_w.op, "mtd") == 0) {
		int idx = mtd_index_by_name(g_w.target);
		if (idx < 0) {
			rc = -1;
			bsnprintf(msg, sizeof(msg), "没有分区 %s", g_w.target);
		} else {
			uint32_t cnt = 0;
			const struct mtd_info_entry *t = get_mtd_table(&cnt);
			if (gate_current(t[idx].offset, t[idx].size,
			                 msg, sizeof(msg)) != 0) {
				rc = -1;
			} else {
				rc = mtd_restore_partition((uint32_t)idx,
				                           (const uint8_t *)WEB_STAGE_ADDR,
				                           g_w.size, msg, sizeof(msg));
			}
		}
	} else if (bw_strcmp(g_w.op, "nand") == 0) {
		/* Full restore from staged 256MiB RAM image: upload was pure RAM
		 * copy, now write only writable partitions in one pass. */
		if (g_w.next != g_w.size || g_w.size != board_get()->flash_size) {
			bsnprintf(msg, sizeof(msg), "整片恢复: 上传不完整 (%u/%u)",
			          g_w.next, g_w.size);
			rc = -1;
		} else {
			/* Minimal read-only staging check (backup expects 0xfdf61492
			 * at both kernel0/kernel0 slot header CRC @+0x118). */
			{
				const uint8_t *b0 = (const uint8_t *)WEB_STAGE_ADDR + 0x200000U;
				const uint8_t *b1 = (const uint8_t *)WEB_STAGE_ADDR + 0x2200000U;
				uint32_t c0 = (uint32_t)b0[0x118] | ((uint32_t)b0[0x119] << 8) |
				              ((uint32_t)b0[0x11a] << 16) | ((uint32_t)b0[0x11b] << 24);
				uint32_t c1 = (uint32_t)b1[0x118] | ((uint32_t)b1[0x119] << 8) |
				              ((uint32_t)b1[0x11a] << 16) | ((uint32_t)b1[0x11b] << 24);
				bprintf("[STAGE] k0=%08x k1=%08x expect=fdf61492\n",
				        (unsigned)c0, (unsigned)c1);
			}
			rc = restore_full_chunk(0, (const uint8_t *)WEB_STAGE_ADDR,
			                        g_w.size, msg, sizeof(msg));
			/* Read back via our own NAND driver to distinguish write-path
			 * corruption from vendor U-Boot read convention mismatch. */
			{
				static uint8_t rb[2048];
				uint32_t c0, c1;
				if (nand_read_page(0x200000U / NAND_BLOCK_SIZE, 0, rb) == 0) {
					c0 = (uint32_t)rb[0x118] | ((uint32_t)rb[0x119] << 8) |
					     ((uint32_t)rb[0x11a] << 16) | ((uint32_t)rb[0x11b] << 24);
					bprintf("[VERIFY] k0 hdr=%08x fit=%08x%08x\n", (unsigned)c0,
					        (unsigned)((uint32_t)rb[0x1e0] | ((uint32_t)rb[0x1e1] << 8) |
					                   ((uint32_t)rb[0x1e2] << 16) | ((uint32_t)rb[0x1e3] << 24)),
					        (unsigned)((uint32_t)rb[0x1e4] | ((uint32_t)rb[0x1e5] << 8) |
					                   ((uint32_t)rb[0x1e6] << 16) | ((uint32_t)rb[0x1e7] << 24)));
				} else bprintf("[VERIFY] k0 read FAILED\n");
				if (nand_read_page(0x2200000U / NAND_BLOCK_SIZE, 0, rb) == 0) {
					c1 = (uint32_t)rb[0x118] | ((uint32_t)rb[0x119] << 8) |
					     ((uint32_t)rb[0x11a] << 16) | ((uint32_t)rb[0x11b] << 24);
					bprintf("[VERIFY] k1 hdr=%08x fit=%08x%08x\n", (unsigned)c1,
					        (unsigned)((uint32_t)rb[0x1e0] | ((uint32_t)rb[0x1e1] << 8) |
					                   ((uint32_t)rb[0x1e2] << 16) | ((uint32_t)rb[0x1e3] << 24)),
					        (unsigned)((uint32_t)rb[0x1e4] | ((uint32_t)rb[0x1e5] << 8) |
					                   ((uint32_t)rb[0x1e6] << 16) | ((uint32_t)rb[0x1e7] << 24)));
				} else bprintf("[VERIFY] k1 read FAILED\n");
			}
			/* Full kernel0 FIT CRC comparison: staging vs NAND readback.
			 * The ZTE slot FIT CRC lives at 0x60 of slot header; compare
			 * it with crc32_ieee over the FIT blob read back from NAND. */
			{
				const uint8_t *img = (const uint8_t *)WEB_STAGE_ADDR + 0x200000U;
				uint32_t fit_size = (uint32_t)img[0x58] | ((uint32_t)img[0x59] << 8) |
				                    ((uint32_t)img[0x5a] << 16) | ((uint32_t)img[0x5b] << 24);
				uint32_t exp_crc = (uint32_t)img[0x60] | ((uint32_t)img[0x61] << 8) |
				                   ((uint32_t)img[0x62] << 16) | ((uint32_t)img[0x63] << 24);
				uint32_t got_crc = crc32_ieee(img + 0x1e0, fit_size);
				uint32_t nand_crc = 0xffffffffU, blks = (fit_size + NAND_BLOCK_SIZE - 1U) / NAND_BLOCK_SIZE;
				static uint8_t rb[NAND_BLOCK_SIZE];
				uint32_t bi, pi;
				for (bi = 0; bi < blks; bi++) {
					uint32_t blk = 0x200000U / NAND_BLOCK_SIZE + bi;
					for (pi = 0; pi < NAND_PAGES_PER_BLK; pi++) {
						uint32_t want = bi * NAND_BLOCK_SIZE + pi * NAND_PAGE_SIZE;
						uint32_t left = fit_size - want;
						uint32_t take;
						if (want >= fit_size) break;
						take = (left < NAND_PAGE_SIZE) ? left : NAND_PAGE_SIZE;
						if (nand_read_page(blk, pi, rb) != 0) { nand_crc = 0xdeadbeefU; break; }
						nand_crc = crc32_ubi_raw(nand_crc, rb, take);
					}
					if (nand_crc == 0xdeadbeefU) break;
				}
				nand_crc ^= 0xffffffffU;
				bprintf("[VERIFY] fit_size=%u exp=%08x stage_crc=%08x nand_crc=%08x\n",
				        (unsigned)fit_size, (unsigned)exp_crc, (unsigned)got_crc, (unsigned)nand_crc);
			}
			if (!rc) {
				ubi_invalidate_cache();
				bsnprintf(msg, sizeof(msg),
				          "整片恢复完成: 保留原厂 U-Boot，env 及其余分区按备份回写（%u 字节）",
				          g_w.size);
			}
		}
	} else if (bw_strcmp(g_w.op, "ram") == 0) {
		/* staged image at WEB_STAGE_ADDR: boot it directly */
		rc = fit_boot_ram((void *)WEB_STAGE_ADDR);
		if (rc)
			bsnprintf(msg, sizeof(msg), "RAM 启动失败");
	} else {
		rc = -1;
		bsnprintf(msg, sizeof(msg), "不支持的写入类型 %s", g_w.op);
	}
	if (msg[0]) log_add(msg);
	if (msg[0]) log_add("\n");
	{
		uint32_t n = bw_strlen(msg);
		if (n > sizeof(g_commit_msg) - 1) n = sizeof(g_commit_msg) - 1;
		bw_memcpy(g_commit_msg, msg, n);
		g_commit_msg[n] = 0;
	}
	return rc ? -1 : 0;
}

/* ---- handlers ---- */
static int h_status(struct web_resp *r)
{
	struct jb j = { g_status_json, sizeof(g_status_json), 0 };
	int ubi_ready = 0;
	int attached;
	int fast = (g_job.state == JOB_RUNNING) || g_web_pumping ||
	           get_time_ms() < g_ubi_hint_until_ms;

	backup_poll();
	if (fast) {
		ubi_ready = g_ubi_hint_ready;
	} else {
		ubi_get_status(&ubi_ready, NULL, NULL, NULL, NULL);
		g_ubi_hint_ready = ubi_ready;
	}
	attached = ubi_ready;

	jb_printf(&j, "{\"protocol\":%d,\"busy\":%s,\"job\":{\"id\":%u,\"op\":",
	          WEB_PROTOCOL,
	          (g_job.state == JOB_QUEUED || g_job.state == JOB_RUNNING ||
	           g_w.state == WS_OPEN || g_b.state == BK_READY) ? "true" : "false",
	          g_job.id);
	jb_str(&j, g_job.op);
	jb_printf(&j, ",\"state\":\"%s\",\"code\":%d,\"error\":",
	          job_state_names[g_job.state], g_job.code);
	jb_str(&j, g_job.error);
	jb_printf(&j, ",\"phase\":\"%s\",\"done\":%u,\"total\":%u},",
	          g_job.phase, g_job.done, g_job.total);
	jb_printf(&j, "\"write\":{\"id\":%u,\"op\":", g_w.id);
	jb_str(&j, g_w.op);
	jb_printf(&j, ",\"target\":");
	jb_str(&j, g_w.target);
	jb_printf(&j, ",\"state\":\"%s\",\"size\":%u,\"next\":%u,\"chunk\":%u,\"error\":",
	          ws_state_names[g_w.state], g_w.size, g_w.next, g_w.chunk);
	jb_str(&j, g_w.error);
	jb_printf(&j, "},\"backup\":{\"id\":%u,\"state\":\"%s\",\"name\":",
	          g_b.id, g_b.state == BK_READY ? "ready" : g_b.state == BK_STREAMING ? "streaming" : "none");
	jb_str(&j, g_b.name);
	jb_printf(&j, ",\"size\":%u,\"sent\":%u},\"ubi\":{\"attached\":%s,\"part\":\"ubi\",\"free\":0,\"volumes\":[",
	          g_b.size, g_b.sent, attached ? "true" : "false");
	if (attached && !fast) {
		struct ubi_vol_entry vols[16];
		int nv = ubi_list_volumes(vols, 16), i;
		for (i = 0; i < nv; i++) {
			jb_printf(&j, "%s{\"name\":", i ? "," : "");
			jb_str(&j, vols[i].name);
			jb_printf(&j, ",\"size\":%u,\"reserved\":%u,\"dynamic\":%s}",
			          vols[i].used_bytes,
			          vols[i].reserved_pebs * (NAND_BLOCK_SIZE - 2U * NAND_PAGE_SIZE),
			          vols[i].dynamic ? "true" : "false");
		}
	}
	jb_printf(&j, "]},");
	jb_printf(&j, "\"log\":{\"gen\":%u,\"len\":%u,\"cut\":false}}",
	          g_log_gen, g_log_len);

	r->code = 200;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_status_json;
	r->len = j.len;
	return 1;
}

static int h_info(struct web_resp *r)
{
	struct jb j = { g_json, sizeof(g_json), 0 };
	const struct loader_board *bd = board_get();
	uint32_t cnt = 0, i;
	const struct mtd_info_entry *t = get_mtd_table(&cnt);

	jb_printf(&j, "{\"protocol\":%d,\"model\":", WEB_PROTOCOL);
	jb_str(&j, hw_get_model_name());
	jb_printf(&j, ",\"version\":");
	jb_str(&j, "skd848-loader 2026.12");
	jb_printf(&j, ",\"soc\":\"ZX279131\"");
	jb_printf(&j, ",\"board\":{\"name\":");
	jb_str(&j, bd->name);
	jb_printf(&j, ",\"version\":\"2026.12\",\"ports\":\"4x GEPHY (LAN1..4)\"}");
	jb_printf(&j, ",\"ram_bytes\":%u,\"flash_bytes\":%u,", 0x20000000U, bd->flash_size);
	jb_printf(&j, "\"limits\":{\"chunk\":%u,\"ram_max\":%u,\"boot_bytes\":%u},",
	          WEB_CHUNK, (uint32_t)WEB_STAGE_MAX, bd->loader_max);
	jb_printf(&j, "\"names\":{\"boot\":\"loader\",\"nand\":\"spi-nand0\","
	          "\"ubi\":\"ubi\",\"fit\":\"kernel\",\"overlay\":\"rootfs_data\"},");
	jb_printf(&j, "\"mtd\":[");
	for (i = 0; i < cnt; i++) {
		uint32_t a = t[i].offset, b = a + t[i].size;
		int wr = 0;
		if (a == bd->loader_phys && b == a + bd->loader_max)
			wr = 1;
		else if (a == 0x00400000U && b == 0x02200000U) /* ubiconcat0 (after loader slot) */
			wr = 1;
		else if (a == 0x02200000U && b == 0x04200000U) /* kernel1 */
			wr = 1;
		else if (a == 0x04c00000U && b == 0x0ff00000U) /* ubiconcat1 */
			wr = 1;
		jb_printf(&j, "%s{\"name\":", i ? "," : "");
		jb_str(&j, t[i].name);
		jb_printf(&j, ",\"size\":%u,\"erasesize\":%u,\"whole\":false,\"writable\":%s}",
		          t[i].size, NAND_BLOCK_SIZE, wr ? "true" : "false");
	}
	jb_printf(&j, "],\"board_data\":[],\"boot_mode\":\"%s\"}", "kernel");

	r->code = 200;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_json;
	r->len = j.len;
	return 1;
}

static int h_log(const char *path, struct web_resp *r)
{
	struct jb j = { g_log_json, sizeof(g_log_json), 0 };
	uint32_t from = 0, n;
	char piece[4097];

	query_u32(path, "from", &from);
	if (from > g_log_len) from = 0;
	n = g_log_len - from;
	if (n > 4096) n = 4096;
	bw_memcpy(piece, g_log + from, n);
	piece[n] = 0;

	jb_printf(&j, "{\"gen\":%u,\"from\":%u,\"next\":%u,\"len\":%u,\"cut\":false,\"text\":",
	          g_log_gen, from, from + n, g_log_len);
	jb_str(&j, piece);
	jb_printf(&j, "}");

	r->code = 200;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_log_json;
	r->len = j.len;
	return 1;
}

static int h_env(struct web_resp *r)
{
	struct jb j = { g_json, sizeof(g_json), 0 };
	jb_printf(&j, "{\"httpd_ipaddr\":\"192.168.0.1\",\"httpd_netmask\":\"255.255.255.0\","
	          "\"httpd_dhcp\":\"y\",\"httpd_dhcp_start\":\"192.168.0.100\","
	          "\"httpd_dhcp_end\":\"192.168.0.199\",\"ipaddr\":\"192.168.0.1\","
	          "\"netmask\":\"255.255.255.0\",\"serverip\":\"192.168.0.100\","
	          "\"bootcmd\":\"\"}");
	r->code = 200;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_json;
	r->len = j.len;
	return 1;
}

static int h_write_open(const char *body, struct web_resp *r)
{
	char op[16] = "", target[64] = "";
	uint32_t size = 0;

	if (g_job.state == JOB_QUEUED || g_job.state == JOB_RUNNING ||
	    g_w.state == WS_OPEN || g_b.state == BK_READY) {
		r->code = 409;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"busy\"}";
		r->len = 15;
		return 1;
	}
	if (json_get_str(body, "op", op, sizeof(op)) ||
	    json_get_u32(body, "size", &size) || !size) {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"invalid write request\"}";
		r->len = 30;
		return 1;
	}
	json_get_str(body, "target", target, sizeof(target));

	if (bw_strcmp(op, "uboot") != 0 && bw_strcmp(op, "sysupgrade") != 0 &&
	    bw_strcmp(op, "mtd") != 0 && bw_strcmp(op, "nand") != 0 &&
	    bw_strcmp(op, "ram") != 0) {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"unknown write op\"}";
		r->len = 28;
		return 1;
	}
	{
		uint32_t maxsz = WEB_STAGE_MAX;
		if (bw_strcmp(op, "nand") == 0)	/* streaming full restore */
			maxsz = board_get()->flash_size;
		if (size > maxsz) {
			r->code = 400;
			r->ctype = "application/json";
			r->body = (const uint8_t *)"{\"error\":\"image too large\"}";
			r->len = 25;
			return 1;
		}
	}

	bw_memset(&g_w, 0, sizeof(g_w));
	g_w.id = ++g_w_ids;
	{
		uint32_t n = bw_strlen(op);
		if (n > sizeof(g_w.op) - 1) n = sizeof(g_w.op) - 1;
		bw_memcpy(g_w.op, op, n);
		g_w.op[n] = 0;
	}
	{
		uint32_t n = bw_strlen(target);
		if (n > sizeof(g_w.target) - 1) n = sizeof(g_w.target) - 1;
		bw_memcpy(g_w.target, target, n);
		g_w.target[n] = 0;
	}
	g_w.size = size;
	g_w.chunk = WEB_CHUNK;
	g_w.next = 0;
	g_w.state = WS_OPEN;

	/* a completed dummy job id so the page's waitJob() returns at once */
	job_new("write-open");
	job_done(0, NULL);

	bsnprintf(g_json, sizeof(g_json), "{\"job\":%u,\"id\":%u,\"chunk\":%u}",
	          g_job.id, g_w.id, g_w.chunk);
	r->code = 202;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_json;
	r->len = (uint32_t)bw_strlen(g_json);
	return 1;
}

static int h_write_chunk(const char *path, const uint8_t *body, uint32_t body_len,
                         struct web_resp *r)
{
	uint32_t off = 0, id = 0;
	const char *p = path + 11; /* after "/api/write/" */

	while (*p >= '0' && *p <= '9') { id = id * 10 + (uint32_t)(*p - '0'); p++; }
	if (query_u32(path, "offset", &off) || !id) {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"missing offset\"}";
		r->len = 25;
		return 1;
	}
	if (g_w.state != WS_OPEN || g_w.id != id) {
		r->code = 409;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"no such write session\"}";
		r->len = 33;
		return 1;
	}
	if (off != g_w.next || off + body_len > g_w.size) {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"bad chunk offset\"}";
		r->len = 30;
		return 1;
	}
	/* Pure RAM staging during upload (SG350H/G7615 model): no NAND write
	 * inside the RX loop. Full 256MiB restore runs once at commit from
	 * WEB_STAGE_ADDR (0x82000000..0x92000000), clear of PP arena, loader
	 * at 0x93000000, UPLOAD_BUF at 0x94000000, SYNTH_UBI at 0x98000000. */
	bw_memcpy((void *)(WEB_STAGE_ADDR + off), body, body_len);
	if (bw_strcmp(g_w.op, "nand") == 0)
		bprintf("[CHUNK] off=0x%x crc=%08x\n", off,
		        (unsigned)crc32_ieee((const void *)(WEB_STAGE_ADDR + off), body_len));
	g_w.next += body_len;

	bsnprintf(g_json, sizeof(g_json), "{\"job\":0}");
	r->code = 200;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_json;
	r->len = (uint32_t)bw_strlen(g_json);
	return 1;
}


static int find_current_ubi(uint32_t *ubi_off, uint32_t *ubi_size)
{
	static uint8_t dtb[0x8000];
	uint32_t dl = 0, ko = 0, ks = 0;

	if (load_current_dtb(dtb, sizeof(dtb), &dl) != 0)
		return -1;
	return su_scan_dtb(dtb, dl, &ko, &ks, ubi_off, ubi_size);
}

static int h_job(const char *body, struct web_resp *r)
{
	char op[24] = "";

	if (json_get_str(body, "op", op, sizeof(op))) {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"missing op\"}";
		r->len = 21;
		return 1;
	}
	if (g_job.state == JOB_QUEUED || g_job.state == JOB_RUNNING) {
		r->code = 409;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"device busy\"}";
		r->len = 26;
		return 1;
	}

	if (bw_strcmp(op, "write-commit") == 0) {
		uint32_t id = 0;
		json_get_u32(body, "id", &id);
		if (g_w.state != WS_OPEN || g_w.id != id) {
			r->code = 409;
			r->ctype = "application/json";
			r->body = (const uint8_t *)"{\"error\":\"no such write session\"}";
			r->len = 33;
			return 1;
		}
		job_new("write-commit");
		g_job.state = JOB_RUNNING;
		g_job.phase[0] = 0;
		g_job.done = g_job.total = 0;
		g_async_kind = 1;
		g_ubi_hint_until_ms = get_time_ms() + 3000;
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		return 1;
	}
	if (bw_strcmp(op, "write-abort") == 0) {
		uint32_t id = 0;
		json_get_u32(body, "id", &id);
		if (g_w.id == id) g_w.state = WS_NONE;
		job_new("write-abort");
		job_done(0, NULL);
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		return 1;
	}
	if (bw_strcmp(op, "backup-cancel") == 0) {
		g_b.state = BK_NONE;
		job_new("backup-cancel");
		job_done(0, NULL);
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		return 1;
	}
	if (bw_strcmp(op, "ubi-attach") == 0) {
		int ready = 0;
		ubi_get_status(&ready, NULL, NULL, NULL, NULL);
		job_new("ubi-attach");
		if (ready) job_done(0, NULL);
		else {
			char eb[200];
			bsnprintf(eb, sizeof(eb), "UBI 未就绪: %s", g_ubi_dbg[0] ? g_ubi_dbg : "no data");
			job_done(-1, eb);
		}
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		return 1;
	}
	if (bw_strcmp(op, "ubi-rebuild") == 0) {
		log_reset();
		job_new("ubi-rebuild");
		g_job.state = JOB_RUNNING;
		g_job.phase[0] = 0;
		g_job.done = g_job.total = 0;
		g_async_kind = 2;
		g_ubi_hint_until_ms = get_time_ms() + 3000;
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		return 1;
	}
	if (bw_strcmp(op, "reset") == 0) {
		job_new("reset");
		job_done(0, NULL);
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		mdelay(300);
		soc_reset();
		return 1;
	}
	if (bw_strcmp(op, "boot") == 0) {
		/* Boot fixed 0x7700000 FIT; on success never returns. On failure
		 * we are already in Web recovery, so just report back. */
		job_new("boot");
		job_done(0, NULL);
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		mdelay(100); /* let the response reach the browser before booting */
		fit_boot();
		return 1;
	}
	if (bw_strcmp(op, "exit") == 0) {
		job_new("exit");
		job_done(0, NULL);
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		web_request_exit();
		return 1;
	}
	if (bw_strcmp(op, "command") == 0) {
		char cmd[128] = "";
		json_get_str(body, "command", cmd, sizeof(cmd));
		log_reset();
		job_new("command");
		if (bw_strcmp(cmd, "reset") == 0 || bw_strcmp(cmd, "reboot") == 0) {
			log_add("resetting...\n");
			job_done(0, NULL);
			soc_reset();
		} else if (bw_strcmp(cmd, "boot") == 0) {
			log_add("booting...\n");
			job_done(0, NULL);
			fit_boot();
		} else {
			log_add("unknown command: ");
			log_add(cmd);
			log_add("\n");
			job_done(-1, "未知命令");
		}
		bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
		r->code = 200;
		r->ctype = "application/json";
		r->body = (const uint8_t *)g_json;
		r->len = (uint32_t)bw_strlen(g_json);
		return 1;
	}

	r->code = 400;
	r->ctype = "application/json";
	r->body = (const uint8_t *)"{\"error\":\"unknown op\"}";
	r->len = 22;
	return 1;
}

static int h_backup_open(const char *body, struct web_resp *r)
{
	char kind[8] = "", target[64] = "";
	int idx;

	if (json_get_str(body, "kind", kind, sizeof(kind)) ||
	    json_get_str(body, "target", target, sizeof(target))) {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"invalid backup request\"}";
		r->len = 31;
		return 1;
	}
	if (bw_strcmp(kind, "mtd") == 0) {
		idx = mtd_index_by_name(target);
		if (idx < 0) {
			r->code = 404;
			r->ctype = "application/json";
			r->body = (const uint8_t *)"{\"error\":\"no such mtd\"}";
			r->len = 23;
			return 1;
		}
		bw_memset(&g_b, 0, sizeof(g_b));
		g_b.id = ++g_b_ids;
		g_b.mtd_idx = idx;
		g_b.state = BK_READY;
		g_b.size = web_prepare_mtd_backup(idx);
		g_b.touched = get_time_ms();
		bsnprintf(g_b.name, sizeof(g_b.name), "%s.bin", target);
	} else if (bw_strcmp(kind, "ubi") == 0) {
		uint32_t vsz = 0;
		if (ubi_read_volume(target, (uint8_t *)WEB_STAGE_ADDR,
		                    WEB_STAGE_MAX, &vsz) != 0) {
			r->code = 404;
			r->ctype = "application/json";
			r->body = (const uint8_t *)"{\"error\":\"no such ubi volume\"}";
			r->len = 30;
			return 1;
		}
		bw_memset(&g_b, 0, sizeof(g_b));
		g_b.id = ++g_b_ids;
		g_b.mtd_idx = -1;
		g_b.state = BK_READY;
		g_b.size = vsz;
		g_b.touched = get_time_ms();
		bsnprintf(g_b.name, sizeof(g_b.name), "%s.bin", target);
	} else {
		r->code = 400;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"unknown backup kind\"}";
		r->len = 30;
		return 1;
	}

	job_new("backup");
	job_done(0, NULL);
	bsnprintf(g_json, sizeof(g_json), "{\"job\":%u}", g_job.id);
	r->code = 200;
	r->ctype = "application/json";
	r->body = (const uint8_t *)g_json;
	r->len = (uint32_t)bw_strlen(g_json);
	return 1;
}

static int h_backup_get(const char *path, struct web_resp *r)
{
	uint32_t id = 0;
	const char *p = path + 12;
	while (*p >= '0' && *p <= '9') { id = id * 10 + (uint32_t)(*p - '0'); p++; }
	if (!id || g_b.state != BK_READY || g_b.id != id) {
		r->code = 404;
		r->ctype = "application/json";
		r->body = (const uint8_t *)"{\"error\":\"no such backup\"}";
		r->len = 25;
		return 1;
	}
	g_b.state = BK_STREAMING;
	g_b.sent = 0;
	g_b.touched = get_time_ms();
	r->is_backup = 1;
	r->code = 200;
	r->ctype = "application/octet-stream";
	{
		static char bk_hdr[160];
		bsnprintf(bk_hdr, sizeof(bk_hdr),
		          "Content-Disposition: attachment; filename=\"%s\"\r\n",
		          g_b.name);
		r->extra_hdr = bk_hdr;
	}
	if (g_b.mtd_idx >= 0) {
		r->body = NULL;
		r->len = g_b.size;
		r->stream_mtd = g_b.mtd_idx;
	} else {
		r->body = (const uint8_t *)WEB_STAGE_ADDR;
		r->len = g_b.size;
		r->stream_mtd = -1;
	}
	return 1;
}

void webapi_backup_stream_end(int complete)
{
	if (g_b.state != BK_STREAMING)
		return;
	g_b.state = complete ? BK_NONE : BK_READY;
	g_b.touched = get_time_ms();
	if (complete) {
		g_b.id = 0;
		g_b.size = 0;
		g_b.mtd_idx = -1;
	}
}

static void backup_poll(void)
{
	if (g_b.state == BK_READY &&
	    (get_time_ms() - g_b.touched) > 60000ULL) {
		g_b.state = BK_NONE;
		g_b.id = 0;
	}
}

/* ---- entry ---- */
void web_job_progress(const char *phase, uint32_t done, uint32_t total)
{
	if (phase) {
		uint32_t n = bw_strlen(phase);
		if (n > sizeof(g_job.phase) - 1) n = sizeof(g_job.phase) - 1;
		bw_memcpy(g_job.phase, phase, n);
		g_job.phase[n] = 0;
	}
	g_job.done = done;
	g_job.total = total;
}

/* Advance one queued long job.  Called from the HTTP server main loop after
 * the request that queued it has already been answered (202/job id); the
 * NAND layer pumps eth_poll_rx() every few page ops so status/ping stay alive. */
void webapi_poll(void)
{
	int kind = g_async_kind;
	if (!kind)
		return;
	g_async_kind = 0;
	if (kind == 1) {
		int rc = do_commit();
		job_done(rc ? -1 : 0, rc ? (g_commit_msg[0] ? g_commit_msg : "commit failed") : NULL);
		g_w.state = rc ? WS_FAILED : WS_DONE;
		if (!rc && bw_strcmp(g_w.op, "sysupgrade") == 0)
			g_ubi_hint_ready = 1;
		g_ubi_hint_until_ms = 0;
	} else if (kind == 2) {
		char msg[160];
		int rc;
		uint32_t uo = 0, us = 0;
		msg[0] = 0;
		if (find_current_ubi(&uo, &us) == 0 &&
		    gate_current(uo, us, msg, sizeof(msg)) == 0)
			rc = ubi_rebuild_region(uo / NAND_BLOCK_SIZE,
			                        us / NAND_BLOCK_SIZE,
			                        msg, sizeof(msg));
		else {
			rc = -1;
			if (!msg[0])
				bsnprintf(msg, sizeof(msg), "门控: 无法定位可写 UBI 分区");
		}
		log_add(msg); log_add("\n");
		job_done(rc ? -1 : 0, rc ? msg : NULL);
		if (!rc)
			g_ubi_hint_ready = 1;
		g_ubi_hint_until_ms = 0;
	}
}

int webapi_handle(const char *method, const char *path,
                  const uint8_t *body, uint32_t body_len,
                  struct web_resp *r)
{
	bw_memset(r, 0, sizeof(*r));
	r->stream_mtd = -1;

	/* While a long job pumps the network from inside the NAND layer, only
	 * serve the lightweight GET status/log endpoints (nested requests must
	 * not touch the upload buffer or start new flash ops). */
	if (g_web_pumping) {
		if (bw_strcmp(method, "GET") == 0 &&
		    bw_strcmp(path, "/api/status") == 0) return h_status(r);
		if (bw_strcmp(method, "GET") == 0 &&
		    bw_strncmp(path, "/api/log", 8) == 0) return h_log(path, r);
		return 0;
	}

	if (bw_strcmp(method, "GET") == 0 && bw_strcmp(path, "/") == 0) {
		r->code = 200;
		r->ctype = "text/html; charset=utf-8";
		r->extra_hdr = "Content-Encoding: gzip\r\n";
		r->body = page_html_gz;
		r->len = PAGE_HTML_GZ_LEN;
		return 1;
	}
	if (bw_strcmp(method, "GET") == 0) {
		if (bw_strcmp(path, "/api/status") == 0) return h_status(r);
		if (bw_strcmp(path, "/api/info") == 0) return h_info(r);
		if (bw_strncmp(path, "/api/log", 8) == 0) return h_log(path, r);
		if (bw_strcmp(path, "/api/env") == 0) return h_env(r);
		if (bw_strncmp(path, "/api/backup/", 12) == 0) return h_backup_get(path, r);
	}
	if (bw_strcmp(method, "POST") == 0) {
		char bcopy[2048];
		uint32_t n = body_len < sizeof(bcopy) - 1 ? body_len : sizeof(bcopy) - 1;
		bw_memcpy(bcopy, body, n);
		bcopy[n] = 0;

		if (bw_strncmp(path, "/api/write/", 11) == 0)
			return h_write_chunk(path, body, body_len, r);
		if (bw_strcmp(path, "/api/write") == 0) return h_write_open(bcopy, r);
		if (bw_strcmp(path, "/api/job") == 0) return h_job(bcopy, r);
		if (bw_strcmp(path, "/api/backup") == 0) return h_backup_open(bcopy, r);
	}
	return 0;
}
