// SPDX-License-Identifier: MPL-2.0
/*
 * chain.c - the target of a line with several servers, in file-scope assembly so that the
 * registers of an Exec interrupt server are stated and not left to the compiler. Its own
 * translation unit, compiled without LTO: file-scope asm() carries no IR.
 *
 * chain_run - call every server of a line.
 *
 * In:
 *   A1 = the line's struct InterruptLine. The controller calls the line's runner, a struct
 *        Interrupt whose is_Data is the line and whose is_Code is this routine, as Exec calls
 *        an interrupt server: with is_Data in A1.
 *   Nothing else: what the caller has in A5, A6 and D0 is not used.
 *
 * Out, as a server answers:
 *   D0 = 0 and Z set when no server claimed the interrupt; D0 not 0 and Z clear when one did.
 *   D1, A0, A1, A5 and A6 are changed; every other register is as it was.
 *
 * What each server gets, as from Exec, and the line's number as from a controller:
 *   A1 = its is_Data, A5 = its is_Code, A6 = SysBase, D0 = the line's number in the library.
 *
 * Kept in registers that a server must not change, so they last over the calls:
 *   A3 = the line, A2 = the record whose server is called, D3 = the record after it,
 *   D2 = whether a server has claimed.
 *
 * Every server is called, in the list's order, also after one has claimed: on an edge line a
 * second device's interrupt would be lost otherwise, as the edge does not come again.
 *
 * The list is one of struct InterruptServer. It changes only with interrupts off, and this
 * runs in one, so it is read as it is. A record's successor is read before its server is called.
 */
#include <stddef.h>

#include "interrupt_private.h"

#ifndef __INTELLISENSE__ /* no file-scope extended asm there */
__asm__(
	"	.section .text.isr.chain_run,\"ax\"\n"
	"	.even\n"
	"	.globl	_chain_run\n"
	"_chain_run:\n"
	/* What this routine keeps over the servers' calls. A server may change only D0, D1, A0,
	 * A1, A5 and A6, and this routine is called as one, so it saves what it uses of the rest */
	"	movem.l	%%d2-%%d3/%%a2-%%a3,-(%%sp)\n"
	"	movea.l	%%a1,%%a3\n"				   /* A3 = the line, from A1, which each call below loads anew */
	"	moveq	#0,%%d2\n"					   /* D2 = 0: no server has claimed yet */
	"	movea.l	%c[head](%%a3),%%a2\n"		   /* A2 = the first record of the line's list */

	/* For each record. The list ends in a node that is no record: the one whose successor
	 * is NULL. The successor is read now, into a register the server keeps */
	"1:	move.l	(%%a2),%%d3\n"				   /* D3 = A2's successor */
	"	beq.s	2f\n"						   /* NULL: A2 is the list's end, all were called */

	/* Call the record's server as Exec calls an interrupt server */
	"	move.l	%c[number](%%a3),%%d0\n"	   /* D0 = the line's number, what a controller passes too */
	"	movea.l	%c[server](%%a2),%%a0\n"	   /* A0 = the driver's struct Interrupt */
	"	movea.l	%c[data](%%a0),%%a1\n"		   /* A1 = its is_Data */
	"	movea.l	%c[code](%%a0),%%a5\n"		   /* A5 = its is_Code */
	"	movea.l	%c[sysbase](%%a3),%%a6\n"	   /* A6 = SysBase */
	"	jsr	(%%a5)\n"

	/* Its answer is the Z flag: clear when the interrupt was its device's */
	"	sne	%%d0\n"							   /* D0's low byte = 0xFF if it claimed, 0 if not */
	"	or.b	%%d0,%%d2\n"				   /* D2 collects: not 0 once any server claimed */
	"	movea.l	%%d3,%%a2\n"				   /* on to the successor, also after a claim */
	"	bra.s	1b\n"

	/* The answer of the whole line, as a server gives it: D0 and the Z flag */
	"2:	move.l	%%d2,%%d0\n"				   /* D0 = 0, or 0xFF if one claimed */
	"	movem.l	(%%sp)+,%%d2-%%d3/%%a2-%%a3\n" /* movem changes no flag, but the flags are old here... */
	"	tst.l	%%d0\n"						   /* ...so set them last: Z clear = claimed */
	"	rts\n"
	"	.text\n"
	:
	: [head] "i"(offsetof(struct InterruptLine, servers.mlh_Head)),
	  [server] "i"(offsetof(struct InterruptServer, server)),
	  [number] "i"(offsetof(struct InterruptLine, number)),
	  [sysbase] "i"(offsetof(struct InterruptLine, sysBase)),
	  [data] "i"(offsetof(struct Interrupt, is_Data)),
	  [code] "i"(offsetof(struct Interrupt, is_Code)));
#endif
