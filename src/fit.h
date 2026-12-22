#ifndef _G7615_FIT_H
#define _G7615_FIT_H
#include <stdint.h>

#define FIT_BUF_ADDR     0x88000000UL   /* where raw FIT is read into RAM */
#define FIT_MAX_SIZE     0x01f00000UL   /* 31 MiB */
#define KERNEL_LOAD_ADDR 0x80080000UL   /* decompressed kernel target */
#define KERNEL_MAX_SIZE  0x02000000UL   /* 32 MiB */
#define FDT_LOAD_ADDR    0x83ff4000UL   /* fdt blob target (< kernel) */

/* Read raw FIT from NAND kernel partition into FIT_BUF_ADDR, parse default
 * config, inflate kernel to KERNEL_LOAD_ADDR, copy fdt to FDT_LOAD_ADDR,
 * then jump to kernel (never returns on success). Returns -1 on error. */
int fit_has_system(void);
int fit_boot(void);
int fit_boot_ram(void *fit_addr);
int fit_extract_fdt(const uint8_t *fit, uint32_t fit_len, uint32_t *off_out, uint32_t *len_out);

/* gzip inflate: src -> dst, returns decompressed size or -1. */
int gunzip_inflate(const unsigned char *src, unsigned long src_len,
                   unsigned char *dst, unsigned long *dst_len);

#endif
