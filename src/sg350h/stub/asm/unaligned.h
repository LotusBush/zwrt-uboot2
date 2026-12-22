#ifndef _STUB_ASM_UNALIGNED_H
#define _STUB_ASM_UNALIGNED_H
#include <stdint.h>
static inline uint32_t get_unaligned_be32(const void *p) { const uint8_t *b = p; return ((uint32_t)b[0]<<24)|((uint32_t)b[1]<<16)|((uint32_t)b[2]<<8)|b[3]; }
static inline uint64_t get_unaligned_be64(const void *p) { const uint8_t *b = p; return ((uint64_t)get_unaligned_be32(b)<<32) | get_unaligned_be32(b+4); }
static inline uint32_t get_unaligned_le32(const void *p) { const uint8_t *b = p; return b[0]|((uint32_t)b[1]<<8)|((uint32_t)b[2]<<16)|((uint32_t)b[3]<<24); }
static inline void put_unaligned_be32(uint32_t v, void *p) { uint8_t *b = p; b[0]=v>>24; b[1]=v>>16; b[2]=v>>8; b[3]=v; }
static inline void put_unaligned_be64(uint64_t v, void *p) { put_unaligned_be32((uint32_t)(v>>32), p); put_unaligned_be32((uint32_t)v, (uint8_t*)p+4); }
static inline void put_unaligned_le32(uint32_t v, void *p) { uint8_t *b = p; b[0]=v; b[1]=v>>8; b[2]=v>>16; b[3]=v>>24; }
#endif
static inline uint16_t get_unaligned_be16(const void *p) { const uint8_t *b = p; return ((uint16_t)b[0]<<8)|b[1]; }
static inline void put_unaligned_be16(uint16_t v, void *p) { uint8_t *b = p; b[0]=v>>8; b[1]=v; }
