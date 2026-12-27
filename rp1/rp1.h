/* SPDX-License-Identifier: MPL-2.0 */
/*
 * rp1.h - rp1.intc's own: the interrupt lines of the RP1, the I/O chip of a Pi 5, as a
 * controller of interrupt.library.
 *
 * Each peripheral of the RP1 has a line into the RP1's interrupt block. For each line the RP1
 * sends a message over PCIe (MSI-X, message n for line n), which a block of the SoC (MIP)
 * turns into an interrupt of the GIC of its own. Emu68 sets up that route when the Pi starts
 * and owns it: the root port, the MSI-X table and MIP. This module touches none of them. It
 * writes one register a line, and only through the copies that change single bits, so it
 * disturbs neither the other lines nor anybody who writes them.
 *
 * The register facts are those of Linux's drivers/mfd/rp1.c; no code was taken from it.
 */
#ifndef RP1_H
#define RP1_H

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* a local in every function, from its context's sysBase */

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/interrupts.h>
#include <exec/libraries.h>
#include <exec/semaphores.h>

#ifdef __INTELLISENSE__
#include <clib/exec_protos.h>
#else
#include <proto/exec.h>
#endif

#include <libraries/interrupt.h>

#include <types.h>

/* These come from CMake */
#if !defined(LIBRARY_NAME) || !defined(LIBRARY_IDSTRING) || !defined(LIBRARY_VERSION) || !defined(LIBRARY_REVISION)
#error "LIBRARY_NAME, LIBRARY_IDSTRING, LIBRARY_VERSION and LIBRARY_REVISION come from CMake"
#endif

/* Above every driver that opens an interrupt library when it starts: Emu68's SD driver is at 20.
 * gic400.library 1.x had this priority */
#define LIBRARY_PRIORITY 126

#define RP1_LINES 64u /* the RP1 has 64 messages; its peripherals use 61 of them */

/*
 * The interrupt block: 4 KB, RP1_INTC_BLOCK bytes from the start of the RP1's peripherals. It
 * has one 32-bit register a line, and shows the same registers at three places:
 *
 *     offset in the block
 *     0x000  +-----------------------------+
 *            | 0x008  line 0               |  The registers themselves: a read gives the line's
 *            | 0x00C  line 1               |  bits, a write replaces all of them.
 *            |  ...                        |
 *            | 0x104  line 63              |
 *            | 0x108  status, two words    |  (not used here)
 *            |  ...                        |
 *     0x800  +-----------------------------+  RP1_REGISTER_SET
 *            | 0x808  line 0               |  The "set" copy: a 1 written sets that bit of the
 *            | 0x80C  line 1               |  line's register, a 0 leaves it as it is.
 *            |  ...                        |
 *            | 0x904  line 63              |
 *            |  ...                        |
 *     0xC00  +-----------------------------+  RP1_REGISTER_CLEAR
 *            | 0xC08  line 0               |  The "clear" copy: a 1 written clears that bit, a
 *            | 0xC0C  line 1               |  0 leaves it as it is.
 *            |  ...                        |
 *            | 0xD04  line 63              |
 *            |  ...                        |
 *     0x1000 +-----------------------------+
 *
 * The bits of a line's register:
 *
 *      31                    4    3     2     1     0
 *     +-----------------------+------+-----+------+------+
 *     |           -           |ACK_EN| ACK | TEST |ENABLE|
 *     +-----------------------+------+-----+------+------+
 *
 * So to enable line 5, write RP1_LINE_ENABLE to 0x800 + 0x008 + 4 * 5 = 0x81C. The module
 * writes only through the two copies and reads only the registers themselves.
 */
#define RP1_INTC_BLOCK 0x108000u
#define RP1_INTC_BYTES 0x1000u

#define RP1_LINE_REGISTER(line) (0x008u + 4u * (line)) /* add one of the next two to write to a copy */
#define RP1_REGISTER_SET 0x800u
#define RP1_REGISTER_CLEAR 0xC00u

/* Masks: the bits of a line's register. TEST is not used */
#define RP1_LINE_ENABLE (1UL << 0)	   /* the line sends messages */
#define RP1_LINE_ACK (1UL << 2)		   /* the last message was handled: send again if the line is still active */
#define RP1_LINE_ACK_ENABLE (1UL << 3) /* after a message, send no other before an acknowledge: a level line */

#define RP1_PARENT_CELLS_MAX 4u /* room for the specifier of a line's interrupt at the parent */

struct Rp1Controller;

/*
 * One line of an RP1.
 *
 * interrupt.library gives a line its target: the struct Interrupt to call when the line rings.
 * What is put on the line's interrupt at the parent (the GIC) depends on the line's trigger:
 *
 *     edge line:    parent --> target             parentServer = the target
 *     level line:   parent --> glue --> target    parentServer = &glue, glueTarget = the target
 *
 * The glue is this module's own server. It calls the target and then acknowledges the line at
 * the RP1, which only a level line needs.
 */
struct Rp1Line
{
	struct Interrupt *parentServer; /* what is on the parent now, to be removed later; NULL while the line is off */
	struct Interrupt glue;			/* level line only: is_Code is rp1_level_run(), is_Data this structure */
	struct Interrupt *glueTarget;	/* level line only: what the glue calls. Written under Disable() */
	volatile ULONG *setRegister;	/* the "set" copy of the line's register: the glue writes the acknowledge there */
	struct ExecBase *sysBase;		/* for the glue, which has no base */
	ULONG parentNumber;				/* the number of the line's interrupt at the parent, while the line is on */
};

struct Rp1Base
{
	struct Library libNode;
	ULONG segList;					 /* the segment list; 0 for a copy in ROM */
	struct ExecBase *sysBase;		 /* from LibInit()'s A6 */
	struct Library *interruptBase;	 /* interrupt.library; NULL before the first open */
	struct SignalSemaphore openLock; /* serialises LibOpen(), which may wait */
	struct Rp1Controller *registered;	 /* the controllers interrupt.library has, linked by their next */
	BOOL registering;				 /* LibOpen() is at it: an open from within leaves it alone */
};

/* One RP1. A tree can have several. */
struct Rp1Controller
{
	struct InterruptController controller; /* what interrupt.library gets; ic_Data points back here */
	struct Rp1Base *base;
	struct Rp1Controller *next;			   /* the next the module registered, or NULL */

	UBYTE *registers;					   /* the 68k address of the interrupt block */

	APTR parentKey;						   /* the node of the controller the messages end at (the GIC) */
	ULONG parentCellCount;				   /* how many cells a specifier has there */
	ULONG parentLineCell;				   /* which of them counts the lines */
	ULONG parentSpecifier[RP1_PARENT_CELLS_MAX]; /* the specifier of message 0 */

	ULONG firstMessage;					   /* the first message the SoC's block takes */
	ULONG messageCount;					   /* how many it takes */
	struct Rp1Line lines[RP1_LINES];
};

/* rp1_controller.c */
void rp1_register_all(struct Rp1Base *base);

/* rp1_glue.c: the glue of a level line; is_Data is the struct Rp1Line */
extern ULONG rp1_level_run(void);

#endif /* RP1_H */
