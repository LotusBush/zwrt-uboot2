#ifndef _STUB_LINUX_ERR_H
#define _STUB_LINUX_ERR_H
#include <linux/errno.h>
#define MAX_ERRNO 4095
static inline void *ERR_PTR(long e) { return (void *)e; }
static inline long PTR_ERR(const void *p) { return (long)p; }
static inline int IS_ERR(const void *p) { return (unsigned long)p >= (unsigned long)-MAX_ERRNO; }
#endif
