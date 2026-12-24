#ifndef _STUB_ASM_IO_H
#define _STUB_ASM_IO_H
#include <stdint.h>
#define __iomem
static inline uint32_t readl(const volatile void *a) { return *(volatile uint32_t *)a; }
static inline uint16_t readw(const volatile void *a) { return *(volatile uint16_t *)a; }
static inline uint8_t readb(const volatile void *a) { return *(volatile uint8_t *)a; }
static inline void writel(uint32_t v, volatile void *a) { *(volatile uint32_t *)a = v; }
static inline void writew(uint16_t v, volatile void *a) { *(volatile uint16_t *)a = v; }
static inline void writeb(uint8_t v, volatile void *a) { *(volatile uint8_t *)a = v; }
#define ioread32 readl
#define iowrite32(v,a) writel(v,a)
static inline void clrbits_le32(volatile void *a, uint32_t m) { writel(readl(a) & ~m, a); }
static inline void setbits_le32(volatile void *a, uint32_t m) { writel(readl(a) | m, a); }
static inline void clrsetbits_le32(volatile void *a, uint32_t c, uint32_t s) { writel((readl(a) & ~c) | s, a); }
#endif
