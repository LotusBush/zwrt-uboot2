#ifndef _STUB_LINUX_BUILD_BUG_H
#define _STUB_LINUX_BUILD_BUG_H
#define BUILD_BUG_ON(x) ((void)sizeof(char[1 - 2 * !!(x)]))
#endif
