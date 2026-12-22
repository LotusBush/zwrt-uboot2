#ifndef _STUB_ASM_CACHE_H
#define _STUB_ASM_CACHE_H
#include "hw.h"
#define ARCH_DMA_MINALIGN 64
void flush_dcache_range(unsigned long start, unsigned long stop);
void invalidate_dcache_range(unsigned long start, unsigned long stop);
#define flush_dcache_range(s, e) dcache_clean_inval_range((void *)(s), (e) - (s))
#define invalidate_dcache_range(s, e) dcache_inval_range((void *)(s), (e) - (s))
static inline uint64_t timer_get_us(void) { return get_time_ms() * 1000ULL; }
#endif
