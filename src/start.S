/* SPDX-License-Identifier: GPL-2.0 */
	.macro UART_MARK ch
	ldr	x7, =0x10d0d000
90:	ldr	w8, [x7, #0x14]
	tbz	w8, #5, 91f
	b	90b
91:	mov	w8, #\ch
	str	w8, [x7, #0x04]
	.endm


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

/* Minimal EL3 exception vectors with PSCI SMC handler. Kernel boots at EL2
 * and issues SMC to EL3 for PSCI_VERSION / CPU_ON / SYSTEM_RESET etc. */
	.section .text.vectors, "ax"
	.align 11
	.global el3_vectors
el3_vectors:
	.macro VEC l
	.align 7
	b	\l
	.endm
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_smc			/* lower EL AArch64 sync (SMC) */
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad
	VEC el3_bad

	.align 2
el3_smc:
	/* direct UART marker 'S' so we can see SMCs from the kernel */
	ldr	x7, =0x10d0d000
1:
	ldr	w8, [x7, #0x14]
	tbz	w8, #5, 2f
	b	1b
2:
	mov	w8, #'S'
	str	w8, [x7, #0x04]
	mov	x5, x0
	ldr	x6, =0x84000000		/* PSCI_VERSION */
	cmp	x5, x6
	b.eq	1f
	ldr	x6, =0xc4000003		/* CPU_ON */
	cmp	x5, x6
	b.eq	2f
	ldr	x6, =0x84000004		/* AFFINITY_INFO */
	cmp	x5, x6
	b.eq	2f
	ldr	x6, =0xc4000004
	cmp	x5, x6
	b.eq	2f
	ldr	x6, =0x8400000f		/* PSCI_FEATURES */
	cmp	x5, x6
	b.eq	2f
	b	2f			/* SYSTEM_RESET/OFF etc: NI */
1:
	mov	x0, #0x20000		/* PSCI v0.2 */
	eret
2:
	ldr	x0, =0xffffffa1		/* ARM_PSCI_RET_NI (-95) */
	eret
el3_bad:
	UART_MARK 'E'
	wfe
	b	el3_bad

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
	/* Keep OEM VBAR_EL3 for PSCI; give EL2 our own vectors so any
	 * early exception prints a marker instead of silently hanging. */
	ldr	x6, =el3_vectors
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
	UART_MARK '2'
	/* --- EL2 -> EL1: U-Boot armv8_switch_to_el1_m --- */
	mrs	x6, cnthctl_el2
	orr	x6, x6, #3		/* EL1PCEN | EL1PCTEN */
	msr	cnthctl_el2, x6
	msr	cntvoff_el2, xzr
	UART_MARK 'a'
	mrs	x6, midr_el1
	msr	vpidr_el2, x6
	mrs	x6, mpidr_el1
	msr	vmpidr_el2, x6
	mov	x6, #0x33ff
	msr	cptr_el2, x6
	msr	hstr_el2, xzr
	mov	x6, #(3 << 20)
	msr	cpacr_el1, x6
	UART_MARK 'b'
	ldr	x6, =0x30d00830
	msr	sctlr_el1, x6
	mov	x6, sp
	msr	sp_el1, x6
	mrs	x6, vbar_el2
	msr	vbar_el1, x6
	UART_MARK 'c'
	mov	x6, #((1 << 31) | (1 << 29))	/* RW AArch64, HCD disabled */
	msr	hcr_el2, x6
	UART_MARK 'd'
	msr	elr_el2, x9
	mov	x6, #0x3c5		/* EL1h, DAIF masked */
	msr	spsr_el2, x6
	mov	x0, x10			/* dtb in x0 */
	UART_MARK '1'
	dsb	sy
	isb
	eret
