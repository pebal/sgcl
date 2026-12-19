// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of tools/coro_stack_spill.py (tests/tools/coro_stack_spill_test.py),
// arm64 Mach-O, assembled only: the clones of coroutines in the form CoroSplit
// gives them (x0 the frame, frame+0 the resume function, null after the final
// suspension, the suspend index a byte at frame+40), each the smallest shape of
// one case the tool decides. The first run (index 0) keeps a stack address at
// frame+24; what each resume does with that slot is the case:
//   _keep.resume       passes it to a call: the defect, reported
//   _number.resume     compares it with the stack pointer, a number only (the
//                      write barrier's stale stack pointer, DESIGN 823): not
//                      reported, reported at the load with --at-load
//   _restored.resume   writes the slot again, an address of its own stack,
//                      before it reads it (the shape of smtp's authenticate,
//                      DESIGN 819 point 5, which a linear scan reports): not
//                      reported, with --at-load neither
//   _rewritten.resume  hands the slot to a callee to write before it reads it
//                      (a frame object built in place): not reported
//   _final.destroy     reads it only on the path of a suspension that rewrote
//                      it, the final one (which leaves it) skipped: not reported
//   _tagged.resume     tests it as a tagged word and leaves it in x8, a scratch
//                      register at a call: not reported
//   _swapped.resume    loads it into a register that an atomic swap (SWPAL)
//                      then loads with the old value, used as an address
//                      after: not reported (SWP's second register is the one
//                      written, its first only read; the shape of a queue's
//                      push, DESIGN 1233 round 3), reported at the load with
//                      --at-load
//   _swapat.resume     uses it as the swap's memory operand: the defect,
//                      reported
	.section	__TEXT,__text,regular,pure_instructions
	.p2align	2

	.globl	"_keep.resume"
"_keep.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lkeep_resumed
	add	x8, sp, #8
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lkeep_out
Lkeep_resumed:
	ldr	x0, [x19, #24]
	bl	_use
	str	xzr, [x19]
Lkeep_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_number.resume"
"_number.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lnumber_resumed
	mov	x8, sp
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lnumber_out
Lnumber_resumed:
	ldr	x9, [x19, #24]
	ldr	x10, [x19, #32]
	sub	x9, x10, x9
	add	x9, x9, #0x200, lsl #12
	cmp	x9, #0x400, lsl #12
	b.lo	Lnumber_near
	mov	x0, x10
	bl	_use
Lnumber_near:
	str	xzr, [x19]
Lnumber_out:
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_restored.resume"
"_restored.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lrestored_resumed
	add	x8, sp, #8
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lrestored_out
Lrestored_resumed:
	add	x8, sp, #8
	str	x8, [x19, #24]
	ldr	x0, [x19, #24]
	bl	_use
	str	xzr, [x19]
Lrestored_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_rewritten.resume"
"_rewritten.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lrewritten_resumed
	add	x8, sp, #8
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lrewritten_out
Lrewritten_resumed:
	add	x0, x19, #24
	bl	_init
	ldr	x0, [x19, #24]
	bl	_use
	str	xzr, [x19]
Lrewritten_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_final.resume"
"_final.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lfinal_resumed
	bl	_ready
	cbz	w0, Lfinal_wait
	add	x8, sp, #8
	str	x8, [x19, #24]
	str	xzr, [x19]
	b	Lfinal_out
Lfinal_wait:
	str	xzr, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lfinal_out
Lfinal_resumed:
	str	xzr, [x19]
Lfinal_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_final.destroy"
"_final.destroy":
	stp	x29, x30, [sp, #-16]!
	mov	x29, sp
	ldr	x8, [x0]
	cbz	x8, Lfinal_done
	ldrb	w8, [x0, #40]
	cmp	w8, #1
	b.ne	Lfinal_done
	ldr	x0, [x0, #24]
	bl	_use
Lfinal_done:
	ldp	x29, x30, [sp], #16
	ret

	.globl	"_tagged.resume"
"_tagged.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Ltagged_resumed
	add	x8, sp, #8
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Ltagged_out
Ltagged_resumed:
	ldr	x8, [x19, #24]
	tbz	x8, #63, Ltagged_plain
	str	xzr, [x19, #24]
Ltagged_plain:
	mov	x0, x19
	bl	_use
	str	xzr, [x19]
Ltagged_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_swapped.resume"
"_swapped.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lswapped_resumed
	add	x8, sp, #8
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lswapped_out
Lswapped_resumed:
	ldr	x20, [x19, #24]
	ldr	x9, [x19, #32]
	ldr	x8, [x19, #48]
	swpal	x8, x20, [x9]
	stlur	x8, [x20, #16]
	str	xzr, [x19]
Lswapped_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret

	.globl	"_swapat.resume"
"_swapat.resume":
	stp	x20, x19, [sp, #-32]!
	stp	x29, x30, [sp, #16]
	add	x29, sp, #16
	sub	sp, sp, #64
	mov	x19, x0
	ldrb	w8, [x0, #40]
	cbnz	w8, Lswapat_resumed
	add	x8, sp, #8
	str	x8, [x19, #24]
	mov	w8, #1
	strb	w8, [x19, #40]
	b	Lswapat_out
Lswapat_resumed:
	ldr	x9, [x19, #24]
	mov	x8, #1
	swpal	x8, x10, [x9]
	str	xzr, [x19]
Lswapat_out:
	add	sp, sp, #64
	ldp	x29, x30, [sp, #16]
	ldp	x20, x19, [sp], #32
	ret
