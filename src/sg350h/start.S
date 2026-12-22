/* SPDX-License-Identifier: GPL-2.0 */

	.section .text.boot, "ax"
	.global _start
_start:
	/* Save U-Boot callee-saved registers, x18 (gd_t), lr, sp */
	adr	x9, _uboot_ctx
	stp	x19, x20, [x9, #0]
	stp	x21, x22, [x9, #16]
	stp	x23, x24, [x9, #32]
	stp	x25, x26, [x9, #48]
	stp	x27, x28, [x9, #64]
	stp	x29, x30, [x9, #80]
	mov	x10, sp
	stp	x18, x10, [x9, #96]

	/* Preserve argc/argv in callee-saved registers before zeroing BSS */
	mov	w19, w0
	mov	x20, x1

	/* Switch to BootWeb private stack (64 KiB) */
	adr	x10, _stack_top_ptr
	ldr	x10, [x10]
	mov	sp, x10

	/* Zero BSS (NOTE: _uboot_ctx is in .data, not .bss) */
	adr	x10, _bss_start_ptr
	ldp	x11, x12, [x10]
1:
	cmp	x11, x12
	b.hs	2f
	stp	xzr, xzr, [x11], #16
	b	1b
2:
	mov	w0, w19
	mov	x1, x20
	bl	loader_main

	/* Restore U-Boot context including x18 and sp */
	adr	x9, _uboot_ctx
	ldp	x18, x10, [x9, #96]
	mov	sp, x10
	ldp	x19, x20, [x9, #0]
	ldp	x21, x22, [x9, #16]
	ldp	x23, x24, [x9, #32]
	ldp	x25, x26, [x9, #48]
	ldp	x27, x28, [x9, #64]
	ldp	x29, x30, [x9, #80]
	ret

	.align 3
_stack_top_ptr:
	.quad	_stack_top
_bss_start_ptr:
	.quad	__bss_start
	.quad	__bss_end

	.section .data
	.align 4
_uboot_ctx:
	.space	112

	.section .text
	.global dcache_clean_range
dcache_clean_range:
	cbz	x1, 2f
	add	x1, x0, x1
	mrs	x3, ctr_el0
	ubfx	x3, x3, #16, #4
	mov	x2, #4
	lsl	x2, x2, x3
	sub	x3, x2, #1
	bic	x0, x0, x3
1:
	dc	cvac, x0
	add	x0, x0, x2
	cmp	x0, x1
	b.lo	1b
2:
	dsb	sy
	ret

	.global dcache_inval_range
dcache_inval_range:
	cbz	x1, 2f
	add	x1, x0, x1
	mrs	x3, ctr_el0
	ubfx	x3, x3, #16, #4
	mov	x2, #4
	lsl	x2, x2, x3
	sub	x3, x2, #1
	bic	x0, x0, x3
1:
	dc	ivac, x0
	add	x0, x0, x2
	cmp	x0, x1
	b.lo	1b
2:
	dsb	sy
	ret

	.global dcache_clean_inval_range
dcache_clean_inval_range:
	cbz	x1, 2f
	add	x1, x0, x1
	mrs	x3, ctr_el0
	ubfx	x3, x3, #16, #4
	mov	x2, #4
	lsl	x2, x2, x3
	sub	x3, x2, #1
	bic	x0, x0, x3
1:
	dc	civac, x0
	add	x0, x0, x2
	cmp	x0, x1
	b.lo	1b
2:
	dsb	sy
	ret

	.global icache_inval_all
icache_inval_all:
	ic	iallu
	dsb	sy
	isb
	ret

	.global read_cntfrq
read_cntfrq:
	mrs	x0, cntfrq_el0
	ret

	.global read_cntpct
read_cntpct:
	isb
	mrs	x0, cntpct_el0
	ret


/* Boot the kernel exactly like SG350H's U-Boot with
 * CONFIG_ARMV8_SWITCH_TO_EL1=y: EL3 -> EL2 -> EL1, kernel runs at EL1
 * and uses SMC to the (our) EL3 PSCI vectors.
 * x0 = fdt pointer, x1 = kernel entry. */
	.section .text.boot, "ax"
	.global boot_kernel_el1
boot_kernel_el1:
	mov	x9, x1			/* kernel entry */
	mov	x10, x0			/* dtb */
	/* --- EL3 -> EL2: U-Boot armv8_switch_to_el2_m --- */
	msr	cptr_el3, xzr
	mov	x6, #0x33ff
	msr	cptr_el2, x6
	msr	cntvoff_el2, xzr
	ldr	x6, =0x30c50830
	msr	sctlr_el2, x6
	mov	x6, sp
	msr	sp_el2, x6
	/* Keep our complete EL3 PSCI vectors in vbar_el3 and migrate
	 * them to vbar_el2/vbar_el1 (same as U-Boot's switch_to_el2_m). */
	mrs	x6, vbar_el3
	msr	vbar_el2, x6
	mov	x6, #0x531
	msr	scr_el3, x6
	adr	x6, g7615_el2_cont
	msr	elr_el3, x6
	mov	x6, #0x3c9
	msr	spsr_el3, x6
	dsb	sy
	isb
	eret

g7615_el2_cont:
	/* --- EL2 -> EL1: U-Boot armv8_switch_to_el1_m --- */
	mrs	x6, cnthctl_el2
	orr	x6, x6, #3		/* EL1PCEN | EL1PCTEN */
	msr	cnthctl_el2, x6
	msr	cntvoff_el2, xzr
	mrs	x6, midr_el1
	msr	vpidr_el2, x6
	mrs	x6, mpidr_el1
	msr	vmpidr_el2, x6
	mov	x6, #0x33ff
	msr	cptr_el2, x6
	msr	hstr_el2, xzr
	mov	x6, #(3 << 20)
	msr	cpacr_el1, x6
	ldr	x6, =0x30d00800
	msr	sctlr_el1, x6
	mov	x6, sp
	msr	sp_el1, x6
	adrp	x6, el1_diag_vectors
	add	x6, x6, :lo12:el1_diag_vectors
	msr	vbar_el1, x6
	mov	x6, #(1 << 31)		/* HCR_HOST_NVHE_FLAGS on A53: RW only, HCD=0 */
	msr	hcr_el2, x6
	adr	x6, el1_tramp
	msr	elr_el2, x6
	mov	x6, #0x3c5		/* EL1h, DAIF masked */
	msr	spsr_el2, x6
	mov	x0, x10			/* dtb in x0 */
	mov	x1, xzr			/* SG350H: x1=x2=x3=0 at kernel entry */
	mov	x2, xzr
	mov	x3, xzr
	dsb	sy
	isb
	eret


/* Enable a minimal identity-mapped MMU + D-cache so the loader's large
 * memsets (SE hash 16 MiB, SE-DDR 32 MiB) and zlib kernel inflate run at
 * cached speed instead of ~2 MB/s device-memory speed.  Works at whatever
 * EL the previous stage entered us in (zxboot usually leaves us at EL2). */
	.section .text, "ax"
	.global dcache_clean_inval_all_sw
dcache_clean_inval_all_sw:
	mrs	x10, clidr_el1
	mov	x11, #0
1:	add	x12, x11, x11, lsl #1
	lsr	x12, x10, x12
	and	x12, x12, #7
	cbz	x12, 4f
	lsl	x13, x11, #1
	msr	csselr_el1, x13
	isb
	mrs	x14, ccsidr_el1
	and	x15, x14, #7
	add	x15, x15, #4
	ubfx	x17, x14, #3, #10
	ubfx	x18, x14, #13, #15
	add	x22, x18, #1
	clz	x23, x22
	mov	x24, #63
	sub	x24, x24, x23
	add	x25, x24, x15
	mov	x26, x17
2:	mov	x19, x18
3:	lsl	x20, x26, x25
	lsl	x21, x19, x15
	orr	x20, x20, x21
	lsl	x21, x11, #1
	orr	x20, x20, x21
	dc	cisw, x20
	subs	x19, x19, #1
	b.ge	3b
	subs	x26, x26, #1
	b.ge	2b
	add	x11, x11, #1
	cmp	x11, #7
	b.lt	1b
4:	dsb	sy
	isb
	ret

	.macro DBGCHAR c
	ldr	x10, =0x10d0d000
9:	ldr	w11, [x10, #0x14]
	tst	w11, #0x20
	b.ne	9b
	mov	w11, #\c
	str	w11, [x10, #4]
	.endm

	.section .text, "ax"
	.global loader_mmu_enable
loader_mmu_enable:
	stp	x19, x20, [sp, #-16]!
	stp	x21, x22, [sp, #-16]!
	stp	x23, x24, [sp, #-16]!
	stp	x25, x26, [sp, #-16]!
	stp	x27, x28, [sp, #-16]!
	stp	x29, x30, [sp, #-16]!
	mrs	x27, CurrentEL
	lsr	x27, x27, #2
	DBGCHAR 'M'
	/* If the previous stage already enabled the MMU, keep its tables. */
	cmp	x27, #3
	b.eq	71f
	cmp	x27, #2
	b.eq	72f
	mrs	x4, sctlr_el1
	b	70f
71:	mrs	x4, sctlr_el3
	b	70f
72:	mrs	x4, sctlr_el2
70:	tst	x4, #1
	b.eq	73f
	DBGCHAR 'S'
	b	74f
73:	bl	dcache_clean_inval_all_sw
	DBGCHAR '1'
	/* Turn off whatever MMU/caches the previous stage left on. */
	cmp	x27, #3
	b.eq	93f
	cmp	x27, #2
	b.eq	92f
	mov	x5, #0x1005
	mrs	x4, sctlr_el1
	bic	x4, x4, x5
	msr	sctlr_el1, x4
	tlbi	vmalle1
	dsb	sy
	isb
	b	90f
92:	mov	x5, #0x1005
	mrs	x4, sctlr_el2
	bic	x4, x4, x5
	msr	sctlr_el2, x4
	tlbi	alle2
	dsb	sy
	isb
	b	90f
93:	mov	x5, #0x1005
	mrs	x4, sctlr_el3
	bic	x4, x4, x5
	msr	sctlr_el3, x4
	tlbi	alle3
	dsb	sy
	isb
90:	DBGCHAR '2'
	adrp	x1, loader_l1_ttb
	add	x1, x1, :lo12:loader_l1_ttb
	mov	x2, #0
	mov	x3, #512
91:	str	x2, [x1], #8
	subs	x3, x3, #1
	b.ne	91b
	sub	x1, x1, #4096
	mov	x2, #0x401
	str	x2, [x1]			/* 0x00000000-0x3fffffff device */
	ldr	x2, =0x80000705
	str	x2, [x1, #16]			/* 0x80000000-0xbfffffff normal */
	mov	x2, #0xff00			/* MAIR: attr0=0x00 dev, attr1=0xff normal */
	cmp	x27, #3
	b.eq	3f
	cmp	x27, #2
	b.eq	2f
	ldr	x3, =0x2080803519		/* EL1: RES1|EPD1|IPS=40b|39-bit VA */
	msr	mair_el1, x2
	msr	tcr_el1, x3
	msr	ttbr0_el1, x1
	b	1f
2:	ldr	x3, =0x80823519		/* EL2: PS=40b at [18:16] */
	msr	mair_el2, x2
	msr	tcr_el2, x3
	msr	ttbr0_el2, x1
	b	1f
3:	ldr	x3, =0x80823519
	msr	mair_el3, x2
	msr	tcr_el3, x3
	msr	ttbr0_el3, x1
1:	dsb	sy
	isb
	DBGCHAR '3'
	cmp	x27, #3
	b.eq	13f
	cmp	x27, #2
	b.eq	12f
	mov	x5, #0x1005
	mrs	x4, sctlr_el1
	orr	x4, x4, x5
	msr	sctlr_el1, x4
	isb
	DBGCHAR '4'
	tlbi	vmalle1
	b	11f
12:	mov	x5, #0x1005
	mrs	x4, sctlr_el2
	orr	x4, x4, x5
	msr	sctlr_el2, x4
	isb
	DBGCHAR '4'
	tlbi	alle2
	b	11f
13:	mov	x5, #0x1005
	mrs	x4, sctlr_el3
	orr	x4, x4, x5
	msr	sctlr_el3, x4
	isb
	DBGCHAR '4'
	tlbi	alle3
11:	dsb	sy
	isb
	ic	iallu
	dsb	sy
	isb
	DBGCHAR '5'
74:	ldp	x29, x30, [sp], #16
	ldp	x27, x28, [sp], #16
	ldp	x25, x26, [sp], #16
	ldp	x23, x24, [sp], #16
	ldp	x21, x22, [sp], #16
	ldp	x19, x20, [sp], #16
	ret

	.section .bss
	.align 12
loader_l1_ttb:
	.space 4096

	.section .text.boot, "ax"
	.global boot_kernel_from_el2
boot_kernel_from_el2:
	mov	x9, x1
	mov	x10, x0
	mrs	x6, cnthctl_el2
	orr	x6, x6, #3
	msr	cnthctl_el2, x6
	msr	cntvoff_el2, xzr
	mrs	x6, midr_el1
	msr	vpidr_el2, x6
	mrs	x6, mpidr_el1
	msr	vmpidr_el2, x6
	mov	x6, #0x33ff
	msr	cptr_el2, x6
	msr	hstr_el2, xzr
	mov	x6, #(3 << 20)
	msr	cpacr_el1, x6
	ldr	x6, =0x30d00800
	msr	sctlr_el1, x6
	mov	x6, sp
	msr	sp_el1, x6
	adrp	x6, el1_diag_vectors
	add	x6, x6, :lo12:el1_diag_vectors
	msr	vbar_el1, x6
	mov	x6, #(1 << 31)
	msr	hcr_el2, x6
	adr	x6, el1_tramp
	msr	elr_el2, x6
	mov	x6, #0x3c5
	msr	spsr_el2, x6
	mov	x0, x10
	mov	x1, xzr
	mov	x2, xzr
	mov	x3, xzr
	dsb	sy
	isb
	eret

/* EL1 trampoline: mark 'K' then jump to the kernel entry in x9. */
	.section .text, "ax"
	.global el1_tramp
el1_tramp:
	stp	x0, x1, [sp, #-16]!
	stp	x2, x3, [sp, #-16]!
	stp	x9, x30, [sp, #-16]!
	bl	el1_dump
	ldp	x9, x30, [sp], #16
	ldp	x2, x3, [sp], #16
	ldp	x0, x1, [sp], #16
	ldr	x11, =0x10d0d000
1:	ldr	w12, [x11, #0x14]
	tst	w12, #0x20
	b.ne	1b
	mov	w12, #'K'
	str	w12, [x11, #0x04]
	br	x9

/* ---- EL1 diagnostic exception vectors (silent-hang triage) -------------
 * If the kernel faults at EL1 we must not use the EL3 vectors (they read
 * esr_el3, which traps again when executed at EL1 -> invisible infinite
 * loop).  Print esr/elr/far and stop.
 */
	.section .text, "ax"
	.global el1_diag_vectors
	.align 11
el1_diag_vectors:
	.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	.align 7
	mov	x16, #\n
	b	el1_fault_common
	.endr

	.align 7
el1_fault_common:
	adrp	x17, el1_fault_stack_top
	add	x17, x17, :lo12:el1_fault_stack_top
	mov	sp, x17
	adrp	x0, .Lel1_fault_fmt
	add	x0, x0, :lo12:.Lel1_fault_fmt
	mov	x1, x16
	mrs	x2, esr_el1
	mrs	x3, elr_el1
	mrs	x4, far_el1
	mrs	x5, spsr_el1
	bl	bprintf
2:	wfi
	b	2b

	.section .rodata, "a"
.Lel1_fault_fmt:
	.asciz "[EL1!] vec=%lu esr=0x%lx elr=0x%lx far=0x%lx spsr=0x%lx\n"

	.section .bss
	.align 4
el1_fault_stack:
	.space 2048
el1_fault_stack_top:

/* ---- Loader (EL3) fault dump: print ESR/ELR/FAR and stop ----------------
 * zxboot's own abort handler is in VBAR_EL3 at loader start; install ours
 * so a loader crash shows the real fault registers instead of just
 * "Synchronous Abort" + watchdog reset.
 */
	.section .text.faultvec, "ax"
	.align 11
	.global loader_fault_vectors
loader_fault_vectors:
	.irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
	.align 7
	mov	x16, #\n
	b	loader_fault_common
	.endr

	.align 7
loader_fault_common:
	mov	x18, sp
	adrp	x17, loader_fault_stack_top
	add	x17, x17, :lo12:loader_fault_stack_top
	mov	sp, x17
	stp	x6, x7, [sp, #-16]!
	stp	x4, x5, [sp, #-16]!
	stp	x2, x3, [sp, #-16]!
	stp	x0, x1, [sp, #-16]!
	stp	x29, x30, [sp, #-16]!
	mrs	x17, CurrentEL
	lsr	x17, x17, #2
	cmp	x17, #3
	b.eq	.Llf_el3
	cmp	x17, #2
	b.eq	.Llf_el2
	mrs	x2, esr_el1
	mrs	x3, elr_el1
	mrs	x4, far_el1
	mrs	x5, spsr_el1
	b	.Llf_got
.Llf_el2:
	mrs	x2, esr_el2
	mrs	x3, elr_el2
	mrs	x4, far_el2
	mrs	x5, spsr_el2
	b	.Llf_got
.Llf_el3:
	mrs	x2, esr_el3
	mrs	x3, elr_el3
	mrs	x4, far_el3
	mrs	x5, spsr_el3
.Llf_got:
	adrp	x0, .Lloader_fault_fmt
	add	x0, x0, :lo12:.Lloader_fault_fmt
	mov	x1, x16
	mov	x6, x18
	ldr	x7, [sp, #64]		/* saved x6 reg value = orig x6 */
	bl	bprintf
	adrp	x0, .Lloader_fault_fmt2
	add	x0, x0, :lo12:.Lloader_fault_fmt2
	ldr	x1, [sp, #8]		/* lr (x30) */
	ldr	x2, [sp, #16]		/* x0 */
	ldr	x3, [sp, #24]		/* x1 */
	ldr	x4, [sp, #32]		/* x2 */
	ldr	x5, [sp, #40]		/* x3 */
	ldr	x6, [sp, #48]		/* x4 */
	ldr	x7, [sp, #56]		/* x5 */
	bl	bprintf
1:	wfi
	b	1b

	.section .rodata, "a"
.Lloader_fault_fmt:
	.asciz "[EL3!] vec=%lu esr=0x%lx elr=0x%lx far=0x%lx spsr=0x%lx sp=0x%lx x6=%lx\n"
.Lloader_fault_fmt2:
	.asciz "[EL3!] lr=0x%lx x0=0x%lx x1=0x%lx x2=0x%lx x3=0x%lx x4=0x%lx x5=0x%lx\n"

	.section .bss
	.align 4
loader_fault_stack:
	.space 2048
loader_fault_stack_top:

	.section .text, "ax"
	.global loader_fault_init
loader_fault_init:
	adrp	x0, loader_fault_vectors
	add	x0, x0, :lo12:loader_fault_vectors
	mrs	x1, CurrentEL
	lsr	x1, x1, #2
	cmp	x1, #3
	b.eq	.Llfi_el3
	cmp	x1, #2
	b.eq	.Llfi_el2
	msr	vbar_el1, x0
	isb
	ret
.Llfi_el2:
	msr	vbar_el2, x0
	isb
	ret
.Llfi_el3:
	msr	vbar_el3, x0
	isb
	ret
