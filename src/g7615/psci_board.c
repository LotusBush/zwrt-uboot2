/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Board PSCI functions for the standalone G7615 loader (EL3).
 * Called from psci_loader.S function tables. Returns are 64-bit so
 * the high half of x0 is always defined for the kernel.
 */
#include <stdint.h>

#define ARM_PSCI_VER_0_2	0x00020000ULL
#define ARM_PSCI_RET_NI		(-1LL)
#define ARM_PSCI_RET_INVAL	(-2LL)

extern void soc_reset(void);

uint64_t psci_version(uint32_t fn)
{
	(void)fn;
	return ARM_PSCI_VER_0_2;
}

int64_t psci_cpu_suspend(uint32_t fn, uint64_t state, uint64_t entry,
			 uint64_t ctx)
{
	(void)fn; (void)state; (void)entry; (void)ctx;
	return ARM_PSCI_RET_NI;
}

int64_t psci_cpu_off(void)
{
	for (;;)
		__asm__ volatile("wfi");
	return 0;
}

int64_t psci_cpu_on(uint32_t fn, uint64_t mpidr, uint64_t entry, uint64_t ctx)
{
	(void)fn; (void)mpidr; (void)entry; (void)ctx;
	/* Secondary core power-up is not wired up; the kernel keeps
	 * running on CPU0 and prints "failed to boot CPUx". */
	return ARM_PSCI_RET_NI;
}

int64_t psci_affinity_info(uint32_t fn, uint64_t target, uint32_t level)
{
	(void)fn;
	if (level != 0)
		return ARM_PSCI_RET_INVAL;
	return ((target & 0xff) == 0) ? 0 : 1; /* ON / OFF */
}

int64_t psci_migrate_info_type(void)
{
	return 0; /* Trusted OS not present */
}

int64_t psci_migrate_info_up_cpu(void)
{
	return 0;
}

int64_t psci_system_off(void)
{
	for (;;)
		__asm__ volatile("wfi");
	return 0;
}

void psci_system_reset(void)
{
	soc_reset();
	for (;;)
		__asm__ volatile("wfi");
}

int64_t psci_features(uint32_t fn)
{
	(void)fn;
	return ARM_PSCI_RET_NI;
}

extern int bprintf(const char *fmt, ...);

void el1_dump(void)
{
	uint64_t el, sctlr, vbar;
	__asm__ volatile("mrs %0, CurrentEL" : "=r"(el));
	__asm__ volatile("mrs %0, SCTLR_EL1" : "=r"(sctlr));
	__asm__ volatile("mrs %0, VBAR_EL1" : "=r"(vbar));
	bprintf("[EL1] CurrentEL=%llu SCTLR_EL1=0x%llx VBAR_EL1=0x%llx\n",
	        (unsigned long long)((el >> 2) & 3U),
	        (unsigned long long)sctlr, (unsigned long long)vbar);
}
