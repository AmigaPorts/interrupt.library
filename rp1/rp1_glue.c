// SPDX-License-Identifier: MPL-2.0
/*
 * rp1_glue.c - what the parent calls for a level line of the RP1, in file-scope assembly. Its
 * own translation unit, compiled without LTO: file-scope asm() carries no IR.
 *
 * Why it is needed. The RP1 reports a level line with a message to the GIC, and then sends no
 * further message for that line until it gets an acknowledge. So somebody has to write that
 * acknowledge after every interrupt, once the driver's server has dealt with the device. The
 * server does not know about it, as it may run on any controller; this routine does it. If
 * the line is still active when the acknowledge arrives, the RP1 sends the next message.
 *
 * An edge line needs no acknowledge: its target goes to the GIC as it is, without this.
 *
 * rp1_level_run - call the target of a level line, then acknowledge the line at the RP1.
 *
 * In, as Exec calls an interrupt server:
 *   A1 = the line's struct Rp1Line. The GIC's line has the struct Interrupt "glue" of that
 *        structure as its server, whose is_Data is the structure and whose is_Code is this.
 *   D0 = the line's number at the GIC, not the RP1's. It goes on to the target.
 *
 * Out, as a server answers:
 *   The target's answer: D0 not 0 and Z clear if it claimed the interrupt, D0 = 0 and Z set
 *   if not. The line is acknowledged in both cases.
 *   D1, A0, A1, A5 and A6 are changed; every other register is as it was.
 *
 * What the target gets, as from Exec:
 *   A1 = its is_Data, A5 = its is_Code, A6 = SysBase, D0 as it came in. The target is a
 *   driver's server, or interrupt.library's routine for a line with several.
 *
 * Only registers that a server may change are used, so none is saved. The target may change
 * them too: the one thing needed after the call, the line, waits on the stack.
 */
#include <stddef.h>

#include "rp1.h"

#include <byteorder.h>

#ifndef __INTELLISENSE__ /* no file-scope extended asm there */
__asm__(
	"	.section .text.isr.rp1_level_run,\"ax\"\n"
	"	.even\n"
	"	.globl	_rp1_level_run\n"
	"_rp1_level_run:\n"
	/* Call the target as Exec calls an interrupt server. D0 is still the caller's */
	"	move.l	%%a1,-(%%sp)\n"				/* the line, for after the call */
	"	movea.l	%c[target](%%a1),%%a0\n"	/* A0 = the target's struct Interrupt */
	"	movea.l	%c[sysbase](%%a1),%%a6\n"	/* A6 = SysBase */
	"	movea.l	%c[data](%%a0),%%a1\n"		/* A1 = the target's is_Data, in place of the line */
	"	movea.l	%c[code](%%a0),%%a5\n"		/* A5 = its is_Code */
	"	jsr	(%%a5)\n"

	/* Its answer is the Z flag. Keep it in D0 at once, before another instruction changes the flag */
	"	sne	%%d0\n"							/* D0's low byte = 0xFF if it claimed, 0 if not */

	/* Acknowledge: the RP1 may send the line's next message. The barrier comes first, so that
	 * what the server wrote to quiet its device has arrived there before the RP1 looks at the
	 * line again. Otherwise the line could still seem active, and ring once for nothing */
	"	movea.l	(%%sp)+,%%a0\n"				/* A0 = the line again */
	"	movea.l	%c[set](%%a0),%%a0\n"		/* A0 = the "set" copy of its register: a 1 sets that bit alone */
	"	nop\n"								/* the barrier: dsb sy on Emu68 */
	"	move.l	#%c[ack],(%%a0)\n"			/* RP1_LINE_ACK, its bytes swapped: the RP1 is little-endian */

	/* Answer what the target answered */
	"	extb.l	%%d0\n"						/* D0 = -1 or 0, from its low byte; sets Z from it: Z clear = claimed */
	"	rts\n"
	"	.text\n"
	:
	: [target] "i"(offsetof(struct Rp1Line, glueTarget)),
	  [set] "i"(offsetof(struct Rp1Line, setRegister)),
	  [sysbase] "i"(offsetof(struct Rp1Line, sysBase)),
	  [data] "i"(offsetof(struct Interrupt, is_Data)),
	  [code] "i"(offsetof(struct Interrupt, is_Code)),
	  [ack] "i"(__builtin_bswap32(RP1_LINE_ACK)));
#endif
