#ifndef _STUB_LINUX_COMPILER_H
#define _STUB_LINUX_COMPILER_H
#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN 1234
#endif
#ifndef __BIG_ENDIAN
#define __BIG_ENDIAN 4321
#endif
#ifndef __BYTE_ORDER
#define __BYTE_ORDER __LITTLE_ENDIAN
#endif
#endif
#ifndef __rcode
#define __rcode
#endif
#ifndef ZEXPORT
#define ZEXPORT
#endif
#ifndef fallthrough
#define fallthrough do {} while (0)
#endif
