/* SPDX-License-Identifier: MPL-2.0 */
/*
 * mip.h - bcm2712-mip.intc's own: a MIP of the BCM2712, the SoC of a Pi 5, as a controller of
 * interrupt.library.
 *
 * A device on PCIe raises a message interrupt (MSI, MSI-X) by writing a value to an address.
 * A MIP ("MSI-X interrupt peripheral") takes such writes for one root port: the value names one
 * of its messages, and each message is an interrupt of the GIC of its own, an edge:
 *
 *     device --> root port --> MIP --> the message's line at the GIC --> the driver's server
 *
 * So the MIP has nothing to read when an interrupt arrives, and this module puts a driver's
 * server on the GIC's line as it is: nothing of the module runs when a message arrives.
 *
 * What the module does: it knows which messages are free, tells a caller the address and the
 * value of those it sets aside, and sets the MIP up once.
 *
 * A Pi 5 has two. MIP0 takes the messages of the RP1 and belongs to Emu68, which marks it
 * "reserved": this module leaves it alone, and rp1.intc reads its node. MIP1 takes those of
 * the PCIe slot.
 *
 * The register facts are those of Linux's drivers/irqchip/irq-bcm2712-mip.c; no code was taken
 * from it.
 */
#ifndef MIP_H
#define MIP_H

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

/* As the other modules: above every driver that opens an interrupt library when it starts */
#define LIBRARY_PRIORITY 126

#define MIP_MESSAGES_MAX 64u /* what a MIP's registers have room for */
#define MIP_WORD_BITS 32u	 /* lines in one word of the map of those set aside */
#define MIP_WORDS (MIP_MESSAGES_MAX / MIP_WORD_BITS)

/*
 * The registers used here, as offsets. Each has one bit a message and comes as a pair: L for
 * the low 32 messages, H for the high 32.
 *
 *     offsets L, H   name      a 1 means
 *     0x20, 0x30     CFG HOST  the message is an edge for the ARM cores
 *     0x40, 0x50     MASK HOST the message does not reach the ARM cores
 *     0x60, 0x70     MASK VPU  the message does not reach the firmware's processor
 */
#define MIP_INT_CFGL_HOST 0x20u
#define MIP_INT_CFGH_HOST 0x30u
#define MIP_INT_MASKL_HOST 0x40u
#define MIP_INT_MASKH_HOST 0x50u
#define MIP_INT_MASKL_VPU 0x60u
#define MIP_INT_MASKH_VPU 0x70u

#define MIP_ALL_MESSAGES 0xFFFFFFFFUL /* the bits of one register */

#define MIP_PARENT_CELLS_MAX 4u /* room for the specifier of a message's interrupt at the parent */

struct MipController;

struct MipBase
{
	struct Library libNode;
	ULONG segList;					 /* the segment list; 0 for a copy in ROM */
	struct ExecBase *sysBase;		 /* from LibInit()'s A6 */
	struct Library *interruptBase;	 /* interrupt.library; NULL before the first open */
	struct SignalSemaphore openLock; /* serialises LibOpen(), which may wait */
	struct MipController *registered; /* the controllers interrupt.library has, linked by their next */
	BOOL registering;				 /* LibOpen() is at it: an open from within leaves it alone */
};

/*
 * One line of a MIP: one message.
 *
 * interrupt.library gives a line its target: the struct Interrupt to call when the message
 * arrives. It goes on the message's interrupt at the parent (the GIC) as it is.
 */
struct MipLine
{
	struct Interrupt *parentServer; /* the target that is on the parent now, to be removed later; NULL without one */
	ULONG parentNumber;				/* the number of the message's interrupt at the parent, while it has a target */
};

/* One MIP. */
struct MipController
{
	struct InterruptController controller; /* what interrupt.library gets; ic_Data points back here */
	struct MipBase *base;
	struct MipController *next; /* the next the module registered, or NULL */

	APTR parentKey;								 /* the node of the controller the messages end at (the GIC) */
	ULONG parentCellCount;						 /* how many cells a specifier has there */
	ULONG parentLineCell;						 /* which of them counts the lines */
	ULONG parentSpecifier[MIP_PARENT_CELLS_MAX]; /* the specifier of value 0, whether the MIP takes it or not */

	ULONG firstValue;  /* the value a device writes for line 0 ("brcm,msi-offset") */
	ULONG addressHigh; /* the PCI address a device writes to, */
	ULONG addressLow;  /* from the second entry of "reg" */

	ULONG setAside[MIP_WORDS]; /* bit n % 32 of word n / 32: line n is set aside for a device */
	struct MipLine lines[MIP_MESSAGES_MAX];
};

/* mip_controller.c */
void mip_register_all(struct MipBase *base);

#endif /* MIP_H */
