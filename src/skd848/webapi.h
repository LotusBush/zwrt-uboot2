/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _WEBAPI_H
#define _WEBAPI_H
#include <stdint.h>

struct web_resp {
	int code;
	const char *ctype;
	const char *extra_hdr;
	const uint8_t *body;
	uint32_t len;
	int stream_mtd;   /* >= 0: stream mtd backup of that index */
	int is_backup;    /* 1: this response is a backup download */
};

/* Called by the HTTP layer when a backup download ends (complete=1) or is
 * aborted (complete=0). */
void webapi_backup_stream_end(int complete);

/* Handle one HTTP request. Returns 1 if handled (r filled), 0 otherwise. */
int webapi_handle(const char *method, const char *path,
                  const uint8_t *body, uint32_t body_len,
                  struct web_resp *r);

/* Cooperative background job (long flash ops) run from the HTTP server loop. */
void webapi_poll(void);
void web_job_progress(const char *phase, uint32_t done, uint32_t total);

/* 1 while the NAND-layer network pump is servicing requests inside a job. */
extern int g_web_pumping;

/* Implemented in eth_httpd.c: prepare mtd backup map, return byte size. */
uint32_t web_prepare_mtd_backup(int mtd_idx);

/* Append a line to the web log buffer (U-Boot-style log endpoint). */
void web_log_add(const char *s);

/* Fast UBI presence probe (EC header + CRC on a few lead PEBs).
 * Returns 1 when an OpenWrt/PonWrt UBI region exists, 0 otherwise. */
int skd848_ubi_present(void);

#endif
