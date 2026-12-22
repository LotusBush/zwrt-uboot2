/* Minimal gzip (deflate) inflate wrapper over U-Boot's zlib inflate. */
#include <stdint.h>
#include <stddef.h>
#include "zlib/zlib.h"
#include "hw.h"
#include "fit.h"

/* Static allocator for zlib's internal state (inflate_state ~ 12KB).
 * A few MB scratch is plenty; placed in BSS. */
#define ZPOOL_SIZE (256 * 1024)
static unsigned char zpool[ZPOOL_SIZE] __attribute__((aligned(16)));
static size_t zpool_used;

void *zalloc_static(size_t sz)
{
	void *p;
	sz = (sz + 15) & ~15;
	if (zpool_used + sz > ZPOOL_SIZE)
		return NULL;
	p = &zpool[zpool_used];
	zpool_used += sz;
	return p;
}
void zfree_static(void *p) { (void)p; /* pool is reset once per boot */ }

int gunzip_inflate(const unsigned char *src, unsigned long src_len,
                   unsigned char *dst, unsigned long *dst_len)
{
	z_stream s;
	int r;

	zpool_used = 0;
	bw_memset(&s, 0, sizeof(s));
	/* gzip header: window bits = 15 + 16 (auto-detect gzip) */
	r = inflateInit2(&s, 15 + 16);
	if (r != Z_OK)
		return -1;
	s.next_in = (Bytef *)src;
	s.avail_in = src_len;
	s.next_out = dst;
	s.avail_out = *dst_len;
	r = inflate(&s, Z_FINISH);
	if (r != Z_STREAM_END) {
		inflateEnd(&s);
		return -1;
	}
	*dst_len = s.total_out;
	inflateEnd(&s);
	return 0;
}

/* zlib checksum functions required by inflate.c (standard signatures). */
unsigned int crc32(unsigned int crc, const unsigned char *buf, unsigned int len)
{
	/* zlib semantics: pre/post invert, matching zlib's crc32() used by
	 * gzip trailer validation. Using raw CRC here makes every gzip
	 * stream fail inflate with Z_DATA_ERROR. */
	if (!buf) return 0;
	return crc32_ubi_raw((uint32_t)crc ^ 0xffffffffU, buf, len) ^ 0xffffffffU;
}

unsigned long adler32(unsigned long adler, const unsigned char *buf, unsigned int len)
{
	uint32_t a = adler & 0xffff, b = (adler >> 16) & 0xffff;
	if (!buf) return 1;
	while (len) {
		unsigned n = len > 5552 ? 5552 : (unsigned)len;
		while (n--) { a += *buf++; b += a; }
		a %= 65521; b %= 65521;
		len -= 5552 < len ? 5552 : len;
	}
	return (b << 16) | a;
}

/* libc memcpy alias for zlib (bw_memcpy is the same). */
void *memcpy(void *dst, const void *src, unsigned long n)
{ return bw_memcpy(dst, src, n); }
void *memset(void *dst, int c, unsigned long n)
{ return bw_memset(dst, c, n); }

/* zutil.c's zcalloc/zcfree call malloc/free (its z_stream zalloc is NULL). */
void *malloc(unsigned long n) { return zalloc_static(n); }
void free(void *p) { zfree_static(p); }
