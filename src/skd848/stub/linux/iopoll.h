#ifndef _STUB_LINUX_IOPOLL_H
#define _STUB_LINUX_IOPOLL_H
#include <linux/types.h>
#include <linux/errno.h>
#define readl_poll_sleep_timeout(addr, val, cond, sleep_us, timeout_us) \
({ uint32_t __t = (timeout_us); int __r = 0; \
   for (;;) { *(volatile uint32_t *)&(val) = *(volatile uint32_t *)(addr); \
              if (cond) break; \
              if (__t <= (timeout_us)) { __t -= (sleep_us); if (!__t) { __r = -110; break; } } \
              udelay(sleep_us); } __r; })
#endif
#include <linux/delay.h>
#define readl_poll_timeout(addr, val, cond, timeout_us) readl_poll_sleep_timeout(addr, val, cond, 1, timeout_us)
