#include <stdint.h>
#include "zutil.h"
#include "inftrees.h"
#include "inffixed.h"
#include "inflate.h"
static inline void schedule(void) {}
static inline uint16_t get_unaligned(const uint16_t *p) { return *p; }
static inline uint32_t get_unaligned32(const uint32_t *p) { return *p; }
void ZLIB_INTERNAL inflate_fast(z_streamp strm, unsigned start);
#undef crc32
#undef adler32
