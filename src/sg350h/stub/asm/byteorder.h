#ifndef _STUB_ASM_BYTEORDER_H
#define _STUB_ASM_BYTEORDER_H
#include <linux/types.h>
#define cpu_to_le32(x) ((__le32)(x))
#define le32_to_cpu(x) ((uint32_t)(x))
#define cpu_to_be32(x) ((__be32)(__builtin_bswap32((uint32_t)(x))))
#define be32_to_cpu(x) (__builtin_bswap32((uint32_t)(x)))
#define cpu_to_le16(x) ((uint16_t)(x))
#define le16_to_cpu(x) ((uint16_t)(x))
#endif
