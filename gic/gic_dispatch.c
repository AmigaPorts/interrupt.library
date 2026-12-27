// SPDX-License-Identifier: MPL-2.0
/*
 * gic_dispatch.c - the GIC's server on INTB_EXTER, in file-scope assembly, and the storm guard
 * it calls. Its own translation unit, compiled without LTO: file-scope asm() carries no IR.
 * From emu68-gic400-library, under its MPL-2.0 option.
 *
 * gic_dispatch - serve every line of the GIC that rings.
 *
 * In, as Exec calls an interrupt server:
 *   A1 = the module's base (struct GicBase): is_Data of the server LibInit() put on INTB_EXTER.
 *
 * Out, as a server answers:
 *   Z clear, D0 = 1, when the GIC had at least one line: Exec ends the chain of level 6.
 *   Z set, D0 = 0, when it had none: the interrupt was somebody else's, Exec goes on.
 *   D1, A0, A1, A5 and A6 are changed; every other register is as it was.
 *
 * What it does, for each line the GIC reports:
 *   1. Acknowledge: read GICC_IAR, which names the line and marks it as being served.
 *   2. Call the line's target, if it has one, as Exec calls a server (A1 = is_Data,
 *      A5 = is_Code, A6 = SysBase) and with the line in D0. The target is a driver's server,
 *      or interrupt.library's routine for a line with several.
 *   3. If the target answered "not mine" (Z set) and the line is guarded, tell the storm guard.
 *   4. End: write what GICC_IAR gave to GICC_EOIR, which lets the line ring again.
 *   5. Read GICC_IAR again, and go on with 2 while it names a line.
 *
 * All lines in one pass: each line left for another pass would cost a level 6 exception with
 * Exec's reads of the Amiga's interrupt registers, all cycles on the Amiga's bus. A pass costs
 * one read of GICC_IAR that says "none".
 *
 * The path of a claimed interrupt is the one of gic400.library plus one branch not taken, the
 * test of the target's answer.
 *
 * Reading GICC_IAR. The GIC's registers are little-endian and the 68k reads big-endian, so
 * the four bytes arrive in the reverse order. The line is in bits 9 to 0, which are in the
 * first two bytes read: two instructions bring them to the low word. The value as read is
 * kept, and written to GICC_EOIR as it is: reversed twice, it arrives as the GIC gave it.
 *
 * "None". GICC_IAR answers 1022 or 1023 when no line rings, and such a number must not be
 * ended. lines is at most GIC_LINES_MAX (1020), so the one comparison with lines finds it.
 *
 * Barriers. None after the read of GICC_IAR (as Linux for a GICv2): device memory keeps the
 * order of accesses to one peripheral, and the value is used at once. The one barrier (NOP is
 * dsb sy on Emu68) sits before the end of interrupt, so that a server's write that dropped a
 * level line has reached its device before the GIC samples the line again.
 *
 * Kept in registers that a server must not change, so they last over the calls:
 *   A2 = the CPU interface's registers (GICC), A3 = the table of targets, A4 = SysBase,
 *   D2 = GICC_IAR as read, D3 = the count of lines, D4 = the base, D5 = the line.
 */
#include <stddef.h>

#include "gic.h"

#include <debug.h>

#ifndef __INTELLISENSE__ /* no file-scope extended asm there */
__asm__(
	"	.section .text.isr.gic_dispatch,\"ax\"\n"
	"	.even\n"
	"	.globl	_gic_dispatch\n"
	"_gic_dispatch:\n"
	/* Save what is used of the registers a server must keep, and load what stays the same
	 * for every line */
	"	movem.l	%%d2-%%d5/%%a2-%%a4,-(%%sp)\n"
	"	move.l	%%a1,%%d4\n"					/* D4 = the base, from A1, which each call below loads anew */
	"	movea.l	%c[cpuif](%%a1),%%a2\n"			/* A2 = the CPU interface's registers */
	"	move.l	%c[lines](%%a1),%%d3\n"			/* D3 = how many lines the GIC has */

	/* Acknowledge: which line rings? The read also marks that line as being served */
	"	move.l	%c[iar](%%a2),%%d2\n"			/* D2 = GICC_IAR as read: its bytes b0 b1 b2 b3, b0 the lowest */
	"	move.l	%%d2,%%d0\n"
	"	swap	%%d0\n"							/* D0 = b2 b3 b0 b1 */
	"	ror.w	#8,%%d0\n"						/* D0's low word = b1 b0: the register's bits 15 to 0 */
	"	andi.l	#%c[linemask],%%d0\n"			/* D0 = bits 9 to 0: the line */
	"	cmp.l	%%d3,%%d0\n"
	"	bcc.s	5f\n"							/* not below lines: "none", the interrupt is not the GIC's */
	"	movea.l	%c[targets](%%a1),%%a3\n"		/* A3 = the table of targets, a pointer a line */
	"	movea.l	%c[sysbase](%%a1),%%a4\n"		/* A4 = SysBase */

	/* For each line that rings: D0 = the line, D2 = GICC_IAR as read */
	"1:	move.l	%%d0,%%d5\n"					/* D5 = the line, for the storm guard: the target may change D0 */
	"	move.l	0(%%a3,%%d0.l*4),%%d1\n"		/* D1 = the line's target */
	"	beq.s	2f\n"							/* NULL: the line has no server. Nothing to call, only end it */

	/* Call the target as Exec calls an interrupt server, with the line in D0 */
	"	movea.l	%%d1,%%a0\n"					/* A0 = the target's struct Interrupt */
	"	movea.l	%c[data](%%a0),%%a1\n"			/* A1 = its is_Data */
	"	movea.l	%c[code](%%a0),%%a5\n"			/* A5 = its is_Code */
	"	movea.l	%%a4,%%a6\n"					/* A6 = SysBase */
	"	jsr	(%%a5)\n"
	"	beq.s	4f\n"							/* it answered Z set, "not mine": to the storm guard, below */

	/* End the line's interrupt: the GIC may signal it again */
	"2:	nop\n"									/* the barrier: the server's writes have reached its device */
	"	move.l	%%d2,%c[eoir](%%a2)\n"			/* GICC_EOIR = GICC_IAR as it was read */

	/* Acknowledge the next line, as above, and stay in the loop while there is one */
	"	move.l	%c[iar](%%a2),%%d2\n"
	"	move.l	%%d2,%%d0\n"
	"	swap	%%d0\n"
	"	ror.w	#8,%%d0\n"
	"	andi.l	#%c[linemask],%%d0\n"
	"	cmp.l	%%d3,%%d0\n"
	"	bcs.s	1b\n"							/* below lines: another line rings */

	/* No line is left. At least one was served: tell Exec the interrupt was the GIC's */
	"	movem.l	(%%sp)+,%%d2-%%d5/%%a2-%%a4\n"	/* movem changes no flag, but the flags are old here... */
	"	moveq	#1,%%d0\n"						/* ...so set them last: D0 = 1, Z clear */
	"	rts\n"

	/* The target did not claim the interrupt (from the call above). A guarded line is
	 * counted, and disabled after too many; then on to the end of the interrupt, as for a
	 * claimed one */
	"4:	movea.l	%%d4,%%a0\n"					/* A0 = the base */
	"	movea.l	%c[guard](%%a0),%%a1\n"			/* A1 = the table of guard bytes, one a line */
	"	btst	#%c[guardon],0(%%a1,%%d5.l)\n"	/* is GIC_GUARD_ON set in the line's byte? */
	"	beq.s	2b\n"							/* no: the line is not watched */
	"	move.l	%%d5,%%d0\n"					/* D0 = the line */
	"	jsr	_gic_unclaimed\n"					/* gic_unclaimed(A0 = the base, D0 = the line), in C below */
	"	bra.s	2b\n"

	/* The first read of GICC_IAR said "none": nothing was served and nothing is ended */
	"5:	movem.l	(%%sp)+,%%d2-%%d5/%%a2-%%a4\n"
	"	moveq	#0,%%d0\n"						/* D0 = 0, Z set: Exec goes on down the chain */
	"	rts\n"
	"	.text\n"
	:
	: [cpuif] "i"(offsetof(struct GicBase, cpuInterface)),
	  [lines] "i"(offsetof(struct GicBase, lines)),
	  [targets] "i"(offsetof(struct GicBase, targets)),
	  [guard] "i"(offsetof(struct GicBase, guard)),
	  [sysbase] "i"(offsetof(struct GicBase, sysBase)),
	  [data] "i"(offsetof(struct Interrupt, is_Data)),
	  [code] "i"(offsetof(struct Interrupt, is_Code)),
	  [iar] "i"(GICC_IAR),
	  [eoir] "i"(GICC_EOIR),
	  [linemask] "i"(GIC_LINE_MASK),
	  [guardon] "i"(0)); /* the bit of GIC_GUARD_ON */
#endif

_Static_assert(GIC_GUARD_ON == 1u << 0, "the dispatcher tests bit 0");

/**
 * gic_unclaimed() - Count a ring that no server claimed, and stop a storm.
 * @gicBase: module base (A0).
 * @line: the line, which is guarded (D0).
 *
 * Called by the dispatcher, in the interrupt. A line that nobody clears rings again as soon as
 * its interrupt ends, and the 68k would not leave level 6 again. After INT_STORM_LIMIT such
 * rings within INT_STORM_WINDOW_US the line is disabled; INTA_Enabled gives it back.
 */
__attribute__((used)) void gic_unclaimed(struct GicBase *gicBase asm("a0"), ULONG line asm("d0"))
{
	struct GicStorm *storm = &gicBase->storms[line];
	u32 now = get_time(&gicBase->clock);

	if (storm->count == 0 || now - storm->start > INT_STORM_WINDOW_US)
	{
		storm->start = now;
		storm->count = 1;
		return;
	}
	if (++storm->count < INT_STORM_LIMIT)
		return;

	gicd_bit_write(gicBase, GICD_ICENABLER, line);
	gicBase->guard[line] |= GIC_GUARD_STORMED;
	Kprintf("[gic] line %ld: %ld interrupts that no server claimed: disabled\n", line, storm->count);
}
