#ifndef _STUB_MALLOC_H
#define _STUB_MALLOC_H
#include <stddef.h>
void *zalloc_static(size_t sz);
void zfree_static(void *p);
#define malloc zalloc_static
#define free zfree_static
#endif
