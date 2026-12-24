#ifndef _STUB_LINUX_TYPES_H
#define _STUB_LINUX_TYPES_H
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;
typedef uint8_t __u8; typedef uint16_t __u16; typedef uint32_t __u32; typedef uint64_t __u64;
typedef uint32_t __le32; typedef uint32_t __be32; typedef uint16_t __le16; typedef uint16_t __be16;
typedef unsigned long ulong; typedef unsigned int uint;
typedef uintptr_t dma_addr_t; typedef uintptr_t phys_addr_t;
typedef _Bool bool;
#define true 1
#define false 0
#ifndef U32_MAX
#define U32_MAX 0xffffffffU
#define U64_MAX 0xffffffffffffffffULL
#endif
#ifndef static_assert
#define static_assert(...) _Static_assert(__VA_ARGS__, #__VA_ARGS__)
#endif
#ifndef ALIGN
#define ALIGN(x, a) (((x) + (a) - 1) & ~((typeof(x))(a) - 1))
#endif
#ifndef READ_ONCE
#define READ_ONCE(x) (*(const volatile typeof(x) *)&(x))
#endif
#ifndef WRITE_ONCE
#define WRITE_ONCE(x, v) (*(volatile typeof(x) *)&(x) = (v))
#endif
#ifndef wmb
#define wmb() __asm__ volatile("dmb ishst" ::: "memory")
#define rmb() __asm__ volatile("dmb ishld" ::: "memory")
#endif
static inline uint32_t lower_32_bits(uint64_t v) { return (uint32_t)v; }
static inline uint32_t upper_32_bits(uint64_t v) { return (uint32_t)(v >> 32); }
#endif
