#ifndef _STUB_LINUX_BITFIELD_H
#define _STUB_LINUX_BITFIELD_H
#include <linux/types.h>
#include <linux/errno.h>
#include <linux/bitops.h>
#define __BF_FIELD_UNMASKED 0
static inline u64 __bf_shf(u64 mask) { u64 s = 0; while (!(mask & 1)) { mask >>= 1; s++; } return s; }
#define FIELD_GET(mask, reg) (((reg) & (mask)) >> __bf_shf(mask))
#define FIELD_PREP(mask, val) (((u64)(val) << __bf_shf(mask)) & (mask))
#endif
