// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
//
// rows.c's rows in the ESP32-P4's vector unit (Espressif calls it PIE): registers q0 to q7, eight dots in each. A row is read
// from a place on 16 bytes and written to one on 8, for the screen's rows are 1080 bytes apart. What each instruction does is
// taken from how Espressif's own library for this chip uses it (esp-dl), and what comes out is compared with the C's before
// it is used (rows_start).
//
// Half of a and half of b, in each dot's three colours at once: what both have, and half of what only one has, less the bits
// that would run into the colour beside it (the mask).
#if defined(__riscv_xesppie)

	.section .rodata
	.align	4
mask:	.word	0x7BEF7BEF, 0x7BEF7BEF, 0x7BEF7BEF, 0x7BEF7BEF

	.text
	.align	4

	.macro	start				// q7: the mask; what is shifted goes one to the right
	la	t3, mask
	esp.vld.128.ip	q7, t3, 0
	li	t4, 1
	esp.movx.w.sar	t4
	.endm
	.macro	half	to, a, b, by		// to = half of each
	esp.xorq	\by, \a, \b
	esp.andq	\to, \a, \b
	esp.vsr.u32	\by, \by
	esp.andq	\by, \by, q7
	esp.vadd.u16	\to, \to, \by
	.endm
	.macro	put	q			// eight dots, to a place on 8 bytes
	esp.vst.l.64.ip	\q, a0, 8
	esp.vst.h.64.ip	\q, a0, 8
	.endm

// void rows_v_copy(uint16_t *o, const uint16_t *a, int groups)
	.global	rows_v_copy
	.type	rows_v_copy, @function
rows_v_copy:
	andi	t5, a2, 1
	srli	a2, a2, 1
	beqz	a2, 2f
1:	esp.vld.128.ip	q0, a1, 16
	esp.vld.128.ip	q1, a1, 16
	put	q0
	put	q1
	addi	a2, a2, -1
	bnez	a2, 1b
2:	beqz	t5, 3f
	esp.vld.128.ip	q0, a1, 16
	put	q0
3:	ret
	.size	rows_v_copy, . - rows_v_copy

// void rows_v_mid(uint16_t *o, const uint16_t *a, const uint16_t *b, int groups)
	.global	rows_v_mid
	.type	rows_v_mid, @function
rows_v_mid:
	start
1:	esp.vld.128.ip	q0, a1, 16
	esp.vld.128.ip	q1, a2, 16
	half	q2, q0, q1, q3
	put	q2
	addi	a3, a3, -1
	bnez	a3, 1b
	ret
	.size	rows_v_mid, . - rows_v_mid

// void rows_v_near(uint16_t *o, const uint16_t *a, const uint16_t *b, int groups): half of a, and half of what lies midway
	.global	rows_v_near
	.type	rows_v_near, @function
rows_v_near:
	start
1:	esp.vld.128.ip	q0, a1, 16
	esp.vld.128.ip	q1, a2, 16
	half	q2, q0, q1, q3
	half	q4, q0, q2, q3
	put	q4
	addi	a3, a3, -1
	bnez	a3, 1b
	ret
	.size	rows_v_near, . - rows_v_near

// void rows_v_zip(uint16_t *o, const uint16_t *a, const uint16_t *b, int groups): 16 dots out for each group
	.global	rows_v_zip
	.type	rows_v_zip, @function
rows_v_zip:
1:	esp.vld.128.ip	q0, a1, 16
	esp.vld.128.ip	q1, a2, 16
	esp.vzip.16	q0, q1
	put	q0
	put	q1
	addi	a3, a3, -1
	bnez	a3, 1b
	ret
	.size	rows_v_zip, . - rows_v_zip

// void rows_v_next(uint16_t *o, const uint16_t *a, int groups): a from its second dot on. Reads eight dots more than that
	.global	rows_v_next
	.type	rows_v_next, @function
rows_v_next:
	li	t4, 2				// (bytes: one dot)
	esp.movx.w.sar.bytes	t4
	esp.vld.128.ip	q0, a1, 16
1:	esp.vld.128.ip	q1, a1, 16
	esp.src.q	q2, q0, q1		// the last seven dots of the one, and the first of the other
	put	q2
	esp.orq	q0, q1, q1
	addi	a2, a2, -1
	bnez	a2, 1b
	ret
	.size	rows_v_next, . - rows_v_next
#endif
