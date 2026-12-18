// SPDX-License-Identifier: GPL-2.0+
/*
 * ZX279133 EL3 interrupt-delivery self test.
 *
 * Arms a Group0 SGI on CPU0 (GICv3 redistributor) and unmasks FIQ while
 * running at EL3 with our own EL3 vector table installed.  If the interrupt
 * is delivered it vectors to el3_exception_vectors' FIQ slot (unhandled
 * dead loop), so the log stops right after "[IRQTEST] armed".  If nothing is
 * delivered the test restores the GIC state and reports it.
 */
#include <config.h>
#include <stdio.h>
#include <linux/io.h>
#include <asm/system.h>

#define GICD_BASE		0x500000UL
#define GICR_BASE		0x540000UL
#define GICR_WAKER		0x0014U
#define GICR_SGI_OFF		0x10000UL
#define GICR_IGROUPR0		(GICR_SGI_OFF + 0x0080U)
#define GICR_ISENABLER0		(GICR_SGI_OFF + 0x0100U)
#define GICR_ICENABLER0		(GICR_SGI_OFF + 0x0180U)
#define GICR_ISPENDR0		(GICR_SGI_OFF + 0x0200U)
#define GICR_ICPENDR0		(GICR_SGI_OFF + 0x0280U)

#define GICD_CTLR		0x0000U

#define r32(a)			(*(volatile u32 *)(unsigned long)(a))
#define w32(a, v)		(*(volatile u32 *)(unsigned long)(a) = (v))

/* ICC system registers */
#define ICC_PMR_EL1		"S3_0_C4_C6_0"
#define ICC_IGRPEN0_EL1		"S3_0_C12_C12_6"
#define ICC_SRE_EL3		"S3_6_C12_C12_5"
#define ICC_CTLR_EL3		"S3_6_C12_C12_4"
#define ICC_IGRPEN1_EL3		"S3_6_C12_C12_7"

#define RD_SYS(reg) ({ u64 __v; asm volatile("mrs %0, " reg : "=r"(__v)); __v; })
#define WR_SYS(reg, val) do { u64 __v = (val); asm volatile("msr " reg ", %0" :: "r"(__v)); } while (0)

extern char el3_exception_vectors[];

static volatile int zx_irqtest_spin;

void zx_el3_irq_selftest(void)
{
	u64 vbar_save;
	u32 ctlr, waker, igroup, sre, pmr, igrpen0;
	int i;

	ctlr = r32(GICD_BASE + GICD_CTLR);
	waker = r32(GICR_BASE + GICR_WAKER);
	igroup = r32(GICR_BASE + GICR_IGROUPR0);
	printf("  [IRQTEST] GICD_CTLR=%08x GICR_WAKER=%08x IGROUPR0=%08x SRE_EL3=%llx PMR=%llx IGRPEN0=%llx IGRPEN1_EL3=%llx CTLR_EL3=%llx\n",
	       ctlr, waker, igroup,
	       (unsigned long long)RD_SYS(ICC_SRE_EL3),
	       (unsigned long long)RD_SYS(ICC_PMR_EL1),
	       (unsigned long long)RD_SYS(ICC_IGRPEN0_EL1),
	       (unsigned long long)RD_SYS(ICC_IGRPEN1_EL3),
	       (unsigned long long)RD_SYS(ICC_CTLR_EL3));

	/* use our own EL3 vectors so a delivered FIQ is deterministic */
	asm volatile("mrs %0, vbar_el3" : "=r"(vbar_save));
	asm volatile("msr vbar_el3, %0" :: "r"((u64)(unsigned long)el3_exception_vectors));
	isb();

	/* SRE for EL3 */
	sre = RD_SYS(ICC_SRE_EL3) | 1;
	WR_SYS(ICC_SRE_EL3, sre);
	isb();

	/* make sure the CPU0 redistributor is awake */
	waker &= ~2U;
	w32(GICR_BASE + GICR_WAKER, waker);
	dsb();
	isb();
	for (i = 0; i < 100000; i++)
		if (!(r32(GICR_BASE + GICR_WAKER) & 4U))
			break;
	printf("  [IRQTEST] WAKER now=%08x\n", r32(GICR_BASE + GICR_WAKER));

	/* secure view: enable Group0 */
	w32(GICD_BASE + GICD_CTLR, ctlr | 1U);
	/* SGI0 -> Group0 */
	w32(GICR_BASE + GICR_IGROUPR0, igroup & ~1U);
	dsb();
	/* enable SGI0 */
	w32(GICR_BASE + GICR_ISENABLER0, 1U);
	dsb();

	/* CPU interface: allow all priorities, enable Group0 */
	pmr = RD_SYS(ICC_PMR_EL1);
	WR_SYS(ICC_PMR_EL1, 0xffULL);
	igrpen0 = RD_SYS(ICC_IGRPEN0_EL1);
	WR_SYS(ICC_IGRPEN0_EL1, igrpen0 | 1ULL);
	isb();

	/* pend SGI0 to self */
	w32(GICR_BASE + GICR_ISPENDR0, 1U);
	dsb();
	isb();

	printf("  [IRQTEST] armed: SGI0(group0) pending, unmasking FIQ at EL3\n");
	asm volatile("msr daifclr, #1" ::: "memory");
	isb();
	for (zx_irqtest_spin = 0; zx_irqtest_spin < 3000000; zx_irqtest_spin++)
		;
	asm volatile("msr daifset, #1" ::: "memory");

	/* clean up */
	w32(GICR_BASE + GICR_ICENABLER0, 1U);
	w32(GICR_BASE + GICR_ICPENDR0, 1U);
	WR_SYS(ICC_IGRPEN0_EL1, igrpen0);
	WR_SYS(ICC_PMR_EL1, pmr);
	w32(GICR_BASE + GICR_IGROUPR0, igroup);
	w32(GICD_BASE + GICD_CTLR, ctlr);
	dsb();
	asm volatile("msr vbar_el3, %0" :: "r"(vbar_save));
	isb();

	printf("  [IRQTEST] result: NO FIQ received in loop -> EL3 interrupt delivery NOT working\n");
}
