#ifndef _STUB_UBOOT_CRC_H
#define _STUB_UBOOT_CRC_H
#include <stdint.h>
#include <stddef.h>
uint32_t crc32_ieee(const void *data, size_t len);
static inline uint32_t crc32(uint32_t crc, const void *buf, uint32_t len)
{
	(void)crc;
	return crc32_ieee(buf, len);
}
#endif
