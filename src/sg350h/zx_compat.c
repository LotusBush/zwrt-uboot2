#include "hw.h"
#include <stddef.h>
int memcmp(const void *a, const void *b, size_t n) { return bw_memcmp(a, b, n); }
size_t strlen(const char *s) { return bw_strlen(s); }
int strcmp(const char *a, const char *b) { return bw_strcmp(a, b); }
int strncmp(const char *a, const char *b, size_t n) { return bw_strncmp(a, b, n); }
void *memmove(void *d, const void *s, size_t n) { uint8_t *dd = d; const uint8_t *ss = s; if (dd < ss) while (n--) *dd++ = *ss++; else { dd += n; ss += n; while (n--) *--dd = *--ss; } return d; }
