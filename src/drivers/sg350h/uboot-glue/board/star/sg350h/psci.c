// SPDX-License-Identifier: GPL-2.0+
/*
 * SG350H (ZX279133) platform PSCI implementation for U-Boot's ARMv8 PSCI
 * framework (arch/arm/cpu/armv8/psci.S).
 *
 * U-Boot stays resident at EL3 and serves the kernel's SMC calls.
 * CPU_ON is not implemented yet: secondary cores stay offline, the kernel
 * prints "failed to boot CPUx" and continues booting on CPU0.
 */

#include <asm/io.h>
#include <asm/psci.h>
#include <asm/secure.h>
#include <asm/system.h>

#define ZX_WDT_BASE		0x14f09000UL
#define ZX_WDT_CONFIG		0x04
#define ZX_WDT_LOAD		0x08
#define ZX_WDT_LOCK		0x1c
#define ZX_WDT_KEY		0x12340000
#define ZX_WDT_CONFIG_VALUE	(ZX_WDT_KEY | 0x1f00)
/* 32768 Hz / 32 = 1024 Hz counter */
#define ZX_WDT_1S		(1024)


/* EL3-side debug trace directly to the ZX UART (DR +0x04, FR +0x14, TXFF bit5) */
static void __secure zx_el3_putc(char c)
{
	volatile u32 *fr = (volatile u32 *)(0x10d0d000UL + 0x14);
	volatile u32 *dr = (volatile u32 *)(0x10d0d000UL + 0x04);
	int i;

	for (i = 0; i < 200000; i++) {
		if (!(*fr & (1u << 5)))
			break;
	}
	*dr = (u32)c;
}

static void __secure zx_el3_puts(const char *s)
{
	while (*s)
		zx_el3_putc(*s++);
}

__secure u32 psci_version(void)
{
	zx_el3_puts("\r\n[EL3] psci_version\r\n");
	return ARM_PSCI_VER_0_2;
}

__secure s32 psci_cpu_suspend(u32 function_id, u32 state, u32 entry,
			      u32 context)
{
	zx_el3_puts("\r\n[EL3] cpu_suspend32\r\n");
	return ARM_PSCI_RET_NI;
}

__secure s32 psci_cpu_suspend_64(u32 function_id, u64 state, u64 entry,
				 u64 context)
{
	zx_el3_puts("\r\n[EL3] cpu_suspend64\r\n");
	return ARM_PSCI_RET_NI;
}

__secure s32 psci_cpu_on_64(u32 function_id, u64 mpidr,
			    u64 entry_point_address, u64 context_id)
{
	zx_el3_puts("\r\n[EL3] cpu_on\r\n");
	/* Secondary core power-up is not wired up yet. */
	return ARM_PSCI_RET_NI;
}

__secure s32 psci_cpu_on(u32 function_id, u32 mpidr, u32 entry_point_address,
			 u32 context_id)
{
	return psci_cpu_on_64(function_id, mpidr, entry_point_address,
			      context_id);
}

__secure s32 psci_affinity_info_64(u32 function_id, u64 target_affinity,
				   u32 lowest_affinity_level)
{
	zx_el3_puts("\r\n[EL3] affinity\r\n");
	if (lowest_affinity_level != 0)
		return ARM_PSCI_RET_INVAL;
	if (target_affinity & ~0xffULL)
		return ARM_PSCI_RET_INVAL;
	/* only CPU0 is online */
	if ((target_affinity & 0xff) == 0)
		return 0; /* PSCI_AFFINITY_LEVEL_ON */
	return 1;	  /* PSCI_AFFINITY_LEVEL_OFF */
}

__secure s32 psci_affinity_info(u32 function_id, u32 target_affinity,
				u32 lowest_affinity_level)
{
	return psci_affinity_info_64(function_id, target_affinity,
				     lowest_affinity_level);
}

__secure s32 psci_cpu_off(void)
{
	while (1)
		asm volatile("wfi");
}

__secure void psci_system_reset(void)
{
	writel(ZX_WDT_KEY, (void *)ZX_WDT_BASE + ZX_WDT_LOCK);
	writel(ZX_WDT_CONFIG_VALUE, (void *)ZX_WDT_BASE + ZX_WDT_CONFIG);
	writel(ZX_WDT_KEY | ZX_WDT_1S, (void *)ZX_WDT_BASE + ZX_WDT_LOAD);
	while (1)
		asm volatile("wfi");
}

__secure void psci_system_off(void)
{
	while (1)
		asm volatile("wfi");
}
