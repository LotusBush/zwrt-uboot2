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
};

/* Handle one HTTP request. Returns 1 if handled (r filled), 0 otherwise. */
int webapi_handle(const char *method, const char *path,
                  const uint8_t *body, uint32_t body_len,
                  struct web_resp *r);

/* Implemented in eth_httpd.c: prepare mtd backup map, return byte size. */
uint32_t web_prepare_mtd_backup(int mtd_idx);

#endif
