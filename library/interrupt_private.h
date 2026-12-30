/* SPDX-License-Identifier: MPL-2.0 */
/*
 * interrupt_private.h - interrupt.library's own: its base, what it keeps for a controller and
 * for a line, and the functions behind its calls.
 *
 * Who may change what:
 *
 *     the list of controllers, a controller's table of lines, a line's list of servers
 *         changed under Disable(), by a task that holds the base's semaphore. So a task that
 *         holds the semaphore may read them as they are. An interrupt, or a task without the
 *         semaphore, reads under Disable() what takes more than one read to be right: a
 *         line's count and flags, a server's record. It reads without Disable() one pointer
 *         of a table, and the list of controllers from its head on (controller_by_number()):
 *         the 68k is one CPU, so a change made with interrupts off is whole for every reader.
 *         That keeps Disable(), two writes on the Amiga's bus, off the way of a mask and an
 *         unmask (attrs.c).
 *     the functions of a controller that change a line (Startup, Shutdown, Retarget)
 *         called with the semaphore held and interrupts on: they may call the library again,
 *         for the line's parent.
 */
#ifndef INTERRUPT_PRIVATE_H
#define INTERRUPT_PRIVATE_H

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* a local in every function, from base->sysBase */

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/interrupts.h>
#include <exec/libraries.h>
#include <exec/lists.h>
#include <exec/semaphores.h>

#ifdef __INTELLISENSE__
#include <clib/exec_protos.h>
#else
#include <proto/exec.h>
#endif

#include <libraries/interrupt.h>

/* These come from CMake */
#if !defined(LIBRARY_NAME) || !defined(LIBRARY_IDSTRING) || !defined(LIBRARY_VERSION) || !defined(LIBRARY_REVISION)
#error "LIBRARY_NAME, LIBRARY_IDSTRING, LIBRARY_VERSION and LIBRARY_REVISION come from CMake"
#endif

/* Above every driver that opens an interrupt library when it starts: Emu68's SD driver is at 20.
 * gic400.library 1.x had this priority */
#ifndef LIBRARY_PRIORITY
#define LIBRARY_PRIORITY 126
#endif

#define MODULE_SUFFIX ".intc" /* a controller's module: <name>.intc */
#define MODULE_NAME_MAX 64u	  /* room for a module's name */

struct InterruptBase
{
	struct Library libNode;
	ULONG segList;				  /* the segment list; 0 for a copy in ROM */
	struct ExecBase *sysBase;	  /* from LibInit()'s A6 */
	struct SignalSemaphore lock;  /* serialises every change of the lists below */
	struct MinList controllers;	  /* struct InterruptController, in the order registered */
	ULONG nextNumber;			  /* the first number of the next controller that asks for any */
};

/*
 * One server of a line. The library's own: a server's struct Interrupt is never linked, as its
 * one node could be in one list only, and the same server can be on two lines at once. A
 * controller on a line of another one (the RP1, the MIP) hands a driver's server on to that
 * line as it is.
 */
struct InterruptServer
{
	struct Node node;		  /* in the line's list; ln_Pri is the server's ln_Pri when it was added */
	struct Interrupt *server; /* what AddInterruptServer() got */
};

/* A line that has servers. Made with the first, freed with the last. */
struct InterruptLine
{
	struct Interrupt runner;   /* the line's target while it has several servers: runs chain_run() on this line */
	struct MinList servers;	   /* a struct InterruptServer each, by priority */
	struct ExecBase *sysBase;  /* for chain_run(), which has no base */
	ULONG number;			   /* the line's number in the library: D0 of a server chain_run() calls */
	ULONG flags;			   /* INTF_ flags: the trigger of all servers, and INTF_UNCHECKED once one of them had it */
	ULONG count;			   /* how many servers */
};

/* controllers.c */
struct InterruptController *controller_by_number(struct InterruptBase *base, ULONG number);
struct InterruptController *controller_by_key(struct InterruptBase *base, APTR key);

/**
 * controller_lines() - Give a controller's table of lines.
 * @controller: a registered controller.
 *
 * The table is what the library keeps in ic_Private: AddInterruptController() allocates it, one
 * pointer for each of the controller's ic_Lines lines, indexed by the line's number at the
 * controller. An entry is NULL while its line has no server. Entries change under Disable(),
 * so an interrupt may read one.
 *
 * Return: the table.
 */
static inline struct InterruptLine **controller_lines(const struct InterruptController *controller)
{
	return (struct InterruptLine **)controller->ic_Private;
}

/* resolve.c */
struct InterruptController *controller_find(struct InterruptBase *base, APTR key);

/* chain.c: the server of a line with several servers; is_Data is the struct InterruptLine */
extern ULONG chain_run(void);

/* The calls */
LONG LibResolveInterrupt(APTR key asm("a0"), CONST ULONG *specifier asm("a1"), ULONG cells asm("d0"),
						 struct InterruptRoute *route asm("a2"), struct InterruptBase *base asm("a6"));
LONG LibAddInterruptServer(ULONG number asm("d0"), ULONG flags asm("d1"), struct Interrupt *server asm("a1"),
						   struct InterruptBase *base asm("a6"));
LONG LibRemInterruptServer(ULONG number asm("d0"), struct Interrupt *server asm("a1"),
						   struct InterruptBase *base asm("a6"));
LONG LibEnableInterrupt(ULONG number asm("d0"), struct InterruptBase *base asm("a6"));
LONG LibDisableInterrupt(ULONG number asm("d0"), struct InterruptBase *base asm("a6"));
ULONG LibGetInterruptAttrsA(ULONG number asm("d0"), CONST struct TagItem *tags asm("a0"),
							struct InterruptBase *base asm("a6"));
ULONG LibSetInterruptAttrsA(ULONG number asm("d0"), CONST struct TagItem *tags asm("a0"),
							struct InterruptBase *base asm("a6"));
struct InterruptController *LibNextInterruptController(struct InterruptController *previous asm("a0"),
													   struct InterruptBase *base asm("a6"));
LONG LibAddInterruptController(struct InterruptController *controller asm("a0"),
							   struct InterruptBase *base asm("a6"));
LONG LibRemInterruptController(struct InterruptController *controller asm("a0"),
							   struct InterruptBase *base asm("a6"));
LONG LibAllocInterruptMessages(APTR key asm("a0"), ULONG count asm("d0"), ULONG flags asm("d1"),
							   struct InterruptMessage *messages asm("a1"), struct InterruptBase *base asm("a6"));
LONG LibFreeInterruptMessages(CONST struct InterruptMessage *messages asm("a0"), ULONG count asm("d0"),
							  struct InterruptBase *base asm("a6"));

#endif /* INTERRUPT_PRIVATE_H */
