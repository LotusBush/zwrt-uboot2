/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Complete EL3 PSCI handler for the standalone G7615 loader.
 *
 * Adapted from the verified SG350H U-Boot arch/arm/cpu/armv8/psci.S:
 * psci_enter/psci_return (save x18..x30 + DAIF + elr_el3), ESR_EL3 EC
 * dispatch (SMC32/SMC64), and the PSCI function-ID tables.
 *
 * The loader stays resident at EL3 and serves the kernel's SMC calls.
 * The kernel runs at EL1 (CONFIG_ARMV8_SWITCH_TO_EL1 style handover).
 * Unlike U-Boot we do not switch to a per-CPU secure stack: the EL3
 * exception stack is the loader's own stack (SP_EL3), which is never
 * touched by the kernel.
 */

	.section .text.vectors, "ax"
	.align 11
	.global el3_exception_vectors
el3_exception_vectors:
	/* Current EL with SP0 */
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	/* Current EL with SPx */
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	/* Lower EL using AArch64 */
	.align 7
	b	el3_handle_sync
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	/* Lower EL using AArch32 */
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled
	.align 7
	b	el3_unhandled

	.text
el3_unhandled:
	/* Emit '!' on UART0 DR so an unexpected EL3 exception is visible. */
	ldr	x9, =0x10d0d004
	mov	w10, #'!'
	str	w10, [x9]
1:	wfe
	b	1b

	.macro	psci_enter
	mrs	x15, DAIF
	stp	x15, xzr, [sp, #-16]!
	ldr	x15, =0x3c0
	msr	DAIF, x15
	stp	x29, x30, [sp, #-16]!
	stp	x27, x28, [sp, #-16]!
	stp	x25, x26, [sp, #-16]!
	stp	x23, x24, [sp, #-16]!
	stp	x21, x22, [sp, #-16]!
	stp	x19, x20, [sp, #-16]!
	mrs	x15, elr_el3
	stp	x18, x15, [sp, #-16]!
	.endm

	.macro	psci_return
	ldp	x18, x15, [sp], #16
	msr	elr_el3, x15
	ldp	x19, x20, [sp], #16
	ldp	x21, x22, [sp], #16
	ldp	x23, x24, [sp], #16
	ldp	x25, x26, [sp], #16
	ldp	x27, x28, [sp], #16
	ldp	x29, x30, [sp], #16
	ldp	x15, xzr, [sp], #16
	msr	DAIF, x15
	eret
	.endm

el3_handle_sync:
	/* mark SMC arrival without clobbering x0-x17 (SMCCC) */
	stp	x0, x1, [sp, #-16]!
	stp	x9, x10, [sp, #-16]!
	ldr	x9, =0x10d0d000
1:	ldr	w10, [x9, #0x14]
	tst	w10, #0x20
	b.ne	1b
	mov	w10, #'S'
	str	w10, [x9, #0x04]
	ldp	x9, x10, [sp], #16
	ldp	x0, x1, [sp], #16
	mrs	x9, esr_el3
	ubfx	x9, x9, #26, #6
	cmp	x9, #0x13
	b.eq	el3_handle_smc32
	cmp	x9, #0x17
	b.eq	el3_handle_smc64
	b	el3_unhandled

el3_handle_smc32:
	ldr	w9, =0x8400001f
	cmp	w0, w9
	b.gt	el3_handle_svc
	ldr	w9, =0x84000000
	cmp	w0, w9
	b.lt	el3_handle_svc
	adr	x9, psci_32_table
	b	el3_handle_psci

el3_handle_smc64:
	ubfx	x9, x0, #30, #1
	cbz	x9, el3_handle_smc32
	ldr	x9, =0xc400001f
	cmp	x0, x9
	b.gt	el3_handle_svc
	ldr	x9, =0xc4000000
	cmp	x0, x9
	b.lt	el3_handle_svc
	adr	x9, psci_64_table
	b	el3_handle_psci

el3_handle_psci:
	psci_enter
1:	ldr	x10, [x9]
	cbz	x10, 3f
	cmp	x10, x0
	b.eq	2f
	add	x9, x9, #16
	b	1b
2:	ldr	x11, [x9, #8]
	blr	x11
	psci_return
3:	mov	w0, #-1
	psci_return

el3_handle_svc:
	mov	w0, #-1
	eret

	.section .rodata, "a"
	.align 3
	.global psci_32_table
psci_32_table:
	.quad	0x84000000, psci_version
	.quad	0x84000001, psci_cpu_suspend
	.quad	0x84000002, psci_cpu_off
	.quad	0x84000003, psci_cpu_on
	.quad	0x84000004, psci_affinity_info
	.quad	0x84000006, psci_migrate_info_type
	.quad	0x84000008, psci_system_off
	.quad	0x84000009, psci_system_reset
	.quad	0x8400000a, psci_migrate_info_up_cpu
	.quad	0x8400000f, psci_features
	.quad	0, 0

	.align 3
	.global psci_64_table
psci_64_table:
	.quad	0xc4000001, psci_cpu_suspend
	.quad	0xc4000003, psci_cpu_on
	.quad	0xc4000004, psci_affinity_info
	.quad	0xc4000007, psci_migrate_info_up_cpu
	.quad	0, 0
