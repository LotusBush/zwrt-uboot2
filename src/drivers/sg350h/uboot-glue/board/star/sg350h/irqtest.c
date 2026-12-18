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

/* ZX279133 denali MAP01 PIO page-read probe.
 *
 * After the register snapshot has been restored, set the chip geometry the
 * same way Linux' denali_select_target() does, then perform one MAP01 page
 * read (page 0) exactly like Linux' denali_pio_read().  Each step is printed
 * before it executes; if the bus read stalls, the log stops at the marker.
 */
#define NAND_REG_BASE	((volatile u32 *)0x01000000UL)
#define NAND_HOST_BASE	((volatile u32 *)0x01080000UL)

static inline u32 nreg(u32 off)
{
	return *(volatile u32 *)((unsigned long)NAND_REG_BASE + off);
}
static inline void nreg_w(u32 off, u32 v)
{
	*(volatile u32 *)((unsigned long)NAND_REG_BASE + off) = v;
}

u32 zx_early_regs[128];
int zx_early_valid;

void zx_reg_capture_early(void)
{
	int i;
	for (i = 0; i < 128; i++)
		zx_early_regs[i] = nreg(i * 0x10);
	zx_early_valid = 1;
}

static void zx_reg_compare_early(void)
{
	int i;
	if (!zx_early_valid) {
		printf("  [REGCMP] no early capture\n");
		return;
	}
	{
		int ndiff = 0;
		for (i = 0; i < 128; i++) {
			u32 cur = nreg(i * 0x10);
			if (cur != zx_early_regs[i]) {
				ndiff++;
				printf("  [REGCMP] [+0x%03x] early=%08x now=%08x\n",
				       i * 0x10, zx_early_regs[i], cur);
			}
		}
		printf("  [REGCMP] %d diffs across 128 regs (0x000..0x7f0)\n",
		       ndiff);
	}
}

void zx_pio_probe(void)
{
	u32 features, intr, iar;
	int i;

	zx_reg_compare_early();

	features = nreg(0x3f0);
	printf("  [PIOPROBE] FEATURES=%08x (INDEX_ADDR=%d DMA=%d)\n", features,
	       !!(features & (1u << 11)), !!(features & (1u << 6)));
	printf("  [PIOPROBE] before: ECC_ENABLE=%08x ECC_CORR=%08x CFG_BLK=%08x CFG_NUM=%08x GINT=%08x INTR_EN=%08x INTR_ST=%08x\n",
	       nreg(0xe0), nreg(0x1b0), nreg(0x6b0), nreg(0x6d0), nreg(0xf0),
	       nreg(0x420), nreg(0x410));

	/* Mirror Linux denali_init() + denali_multidev_fixup() writes. */
	{
		u32 rev = __builtin_bswap16((u16)nreg(0x370));
		u32 nbanks = 1u << (features & 3u);
		u32 devs = nreg(0x250) & 7u;

		if (rev < 0x0501)
			nbanks <<= 1;
		printf("  [PIOPROBE] REVISION=%04x nbanks=%u DEVICES_CONNECTED=%u\n",
		       rev, nbanks, devs);
		nreg_w(0x230, 2);		/* SPARE_AREA_SKIP_BYTES */
		nreg_w(0x10, 0);		/* TRANSFER_SPARE_REG */
		nreg_w(0x60, nbanks == 32 ? 0xffffffffu : ((1u << nbanks) - 1));
		nreg_w(0xd0, 1);		/* CHIP_ENABLE_DONT_CARE */
		nreg_w(0xe0, 1);		/* ECC_ENABLE */
		nreg_w(0x240, 0xffff);		/* SPARE_AREA_MARKER */
		nreg_w(0x280, 1);		/* WRITE_PROTECT */
		if (!devs)
			nreg_w(0x250, 1);	/* DEVICES_CONNECTED */
		nreg_w(0x410, 0xffffffff);	/* clear INTR_STATUS(0) */
		nreg_w(0x420, 0xffffffff);	/* INTR_EN(0) */
		nreg_w(0xf0, 1);		/* GLOBAL_INT_ENABLE */
		dsb();
	}

	/* geometry as Linux denali_select_target() writes it; keep the
	 * TWO_ROW_ADDR_CYCLES value that U-Boot's working reads used */
	iar = nreg(0x190);
	printf("  [PIOPROBE] keeping TWO_ROW_ADDR_CYCLES=%08x\n", iar);
	nreg_w(0x150, 64);		/* PAGES_PER_BLOCK = 131072/2048 */
	nreg_w(0x160, 0);		/* DEVICE_WIDTH (8-bit) */
	nreg_w(0x170, 2048);		/* DEVICE_MAIN_AREA_SIZE */
	nreg_w(0x180, 64);		/* DEVICE_SPARE_AREA_SIZE */
	nreg_w(0x190, iar);		/* TWO_ROW_ADDR_CYCLES */
	nreg_w(0x1b0, (1u << 16) | 4);	/* ECC_CORRECTION: thresh 1, 4-bit */
	nreg_w(0x6b0, 512);		/* CFG_DATA_BLOCK_SIZE */
	nreg_w(0x6c0, 512);		/* CFG_LAST_DATA_BLOCK_SIZE */
	nreg_w(0x6d0, 4);		/* CFG_NUM_DATA_BLOCKS */
	nreg_w(0xe0, 1);		/* ECC_ENABLE */
	dsb();
	isb();

	printf("  [PIOPROBE] geometry set; starting MAP01 page 0 read\n");

	if (features & (1u << 11)) {
		/* indexed access: CTRL then DATA; full 512-word page like
		 * Linux denali_pio_read() */
		*(volatile u32 *)((unsigned long)NAND_HOST_BASE + 0x00) =
			(1u << 26) | 0u;
		printf("  [PIOPROBE] CTRL written, reading DATA...\n");
		for (i = 0; i < 512; i++) {
			iar = *(volatile u32 *)((unsigned long)NAND_HOST_BASE +
						0x10);
			if (i == 0)
				printf("  [PIOPROBE] word0=%08x\n", iar);
		}
		printf("  [PIOPROBE] read 512 words, last=%08x\n", iar);
	} else {
		printf("  [PIOPROBE] direct MAP01 read...\n");
		iar = *(volatile u32 *)((unsigned long)NAND_HOST_BASE +
					(1u << 26));
		printf("  [PIOPROBE] word0=%08x\n", iar);
	}
	dsb();
	intr = nreg(0x410);
	printf("  [PIOPROBE] done: INTR_ST=%08x\n", intr);
	nreg_w(0x410, 0xffffffff);
	dsb();
}


/* Early MAP01 probe: run from board_init() before any U-Boot driver (NAND,
 * net, USB ...) has touched the SoC.  If this still stalls, the controller
 * state inherited from the OEM U-Boot itself cannot do MAP01 PIO.
 * IRQs are masked around the risky read and DAIF is printed.
 */
void zx_pio_probe_early(void)
{
	u64 daif;
	u32 features, iar, rev, nbanks;
	int i;

	(void)i;

	asm volatile("mrs %0, daif" : "=r"(daif));
	features = nreg(0x3f0);
	rev = __builtin_bswap16((u16)nreg(0x370));
	nbanks = 1u << (features & 3u);
	if (rev < 0x0501)
		nbanks <<= 1;
	printf("  [EARLY] daif=%llx FEATURES=%08x REV=%04x nbanks=%u\n",
	       (unsigned long long)daif, features, rev, nbanks);
	printf("  [EARLY] timing: twhr2=%08x tcwaw=%08x re2we=%08x acc=%08x rdlo=%08x rdhi=%08x cs=%08x re2re=%08x\n",
	       nreg(0x100), nreg(0x110), nreg(0x120), nreg(0x130),
	       nreg(0x1f0), nreg(0x200), nreg(0x220), nreg(0x290));
	printf("  [EARLY] misc: eccen=%08x ecccorr=%08x two_row=%08x gint=%08x intr_en=%08x intr_st=%08x dma_en=%08x\n",
	       nreg(0xe0), nreg(0x1b0), nreg(0x190), nreg(0xf0),
	       nreg(0x420), nreg(0x410), nreg(0x700));

	static const u16 offs[] = { 0x10, 0x60, 0xd0, 0xe0, 0xf0, 0x150, 0x160,
		0x170, 0x180, 0x190, 0x1b0, 0x230, 0x240, 0x250, 0x280, 0x410,
		0x420, 0x6b0, 0x6c0, 0x6d0 };
	u32 saved[20];
	for (i = 0; i < 20; i++)
		saved[i] = nreg(offs[i]);

	asm volatile("msr daifset, #3" ::: "memory");
	/* kernel denali_init + select_target writes */
	nreg_w(0x230, 2);
	nreg_w(0x10, 0);
	nreg_w(0x60, nbanks == 32 ? 0xffffffffu : ((1u << nbanks) - 1));
	nreg_w(0xd0, 1);
	nreg_w(0xe0, 1);
	nreg_w(0x240, 0xffff);
	nreg_w(0x280, 1);
	if (!(nreg(0x250) & 7u))
		nreg_w(0x250, 1);
	nreg_w(0x410, 0xffffffff);
	nreg_w(0x420, 0xffffffff);
	nreg_w(0xf0, 1);
	iar = nreg(0x190);
	nreg_w(0x150, 64);
	nreg_w(0x160, 0);
	nreg_w(0x170, 2048);
	nreg_w(0x180, 64);
	nreg_w(0x190, iar);
	nreg_w(0x1b0, (1u << 16) | 4);
	nreg_w(0x6b0, 512);
	nreg_w(0x6c0, 512);
	nreg_w(0x6d0, 4);
	nreg_w(0xe0, 1);
	dsb();
	isb();
	printf("  [EARLY] geometry set, MAP01 page 0 read: CTRL...\n");
	*(volatile u32 *)((unsigned long)NAND_HOST_BASE + 0x00) = (1u << 26) | 0u;
	printf("  [EARLY] CTRL written, reading DATA...\n");
	iar = *(volatile u32 *)((unsigned long)NAND_HOST_BASE + 0x10);
	printf("  [EARLY] word0=%08x intr_st=%08x\n", iar, nreg(0x410));
	dsb();
	for (i = 0; i < 20; i++)
		nreg_w(offs[i], saved[i]);
	dsb();
	printf("  [EARLY] registers restored\n");
	asm volatile("msr daif, %0" :: "r"(daif) : "memory");
}


/* Compact MAP01 page-0 test usable at arbitrary points inside the denali
 * driver.  Saves/restores the 20 registers it writes and clears INTR_ST
 * so it leaves the controller as it found it (if the read completes). */
void zx_map01_test(const char *tag)
{
	static const u16 offs[20] = { 0x10, 0x60, 0xd0, 0xe0, 0xf0, 0x150,
		0x160, 0x170, 0x180, 0x190, 0x1b0, 0x230, 0x240, 0x250, 0x280,
		0x410, 0x420, 0x6b0, 0x6c0, 0x6d0 };
	u32 saved[20], features, rev, nbanks, iar;
	int i;

	for (i = 0; i < 20; i++)
		saved[i] = nreg(offs[i]);
	features = nreg(0x3f0);
	rev = __builtin_bswap16((u16)nreg(0x370));
	nbanks = 1u << (features & 3u);
	if (rev < 0x0501)
		nbanks <<= 1;
	printf("  [MAPTEST] %s: FEATURES=%08x REV=%04x nbanks=%u\n",
	       tag, features, rev, nbanks);
	nreg_w(0x230, 2);
	nreg_w(0x10, 0);
	nreg_w(0x60, nbanks == 32 ? 0xffffffffu : ((1u << nbanks) - 1));
	nreg_w(0xd0, 1);
	nreg_w(0xe0, 1);
	nreg_w(0x240, 0xffff);
	nreg_w(0x280, 1);
	if (!(nreg(0x250) & 7u))
		nreg_w(0x250, 1);
	nreg_w(0x410, 0xffffffff);
	nreg_w(0x420, 0xffffffff);
	nreg_w(0xf0, 1);
	nreg_w(0x150, 64);
	nreg_w(0x160, 0);
	nreg_w(0x170, 2048);
	nreg_w(0x180, 64);
	nreg_w(0x190, nreg(0x190));
	nreg_w(0x1b0, (1u << 16) | 4);
	nreg_w(0x6b0, 512);
	nreg_w(0x6c0, 512);
	nreg_w(0x6d0, 4);
	dsb();
	*(volatile u32 *)((unsigned long)NAND_HOST_BASE + 0x00) = (1u << 26) | 0u;
	printf("  [MAPTEST] %s: CTRL written, reading DATA...\n", tag);
	iar = *(volatile u32 *)((unsigned long)NAND_HOST_BASE + 0x10);
	printf("  [MAPTEST] %s: word0=%08x\n", tag, iar);
	for (i = 1; i < 512; i++)
		iar = *(volatile u32 *)((unsigned long)NAND_HOST_BASE + 0x10);
	printf("  [MAPTEST] %s: 512 words done last=%08x intr_st=%08x\n",
	       tag, iar, nreg(0x410));
	dsb();
	nreg_w(0x410, 0xffffffff);
	for (i = 0; i < 20; i++)
		nreg_w(offs[i], saved[i]);
	dsb();
	printf("  [MAPTEST] %s: restored, PASS\n", tag);
}
