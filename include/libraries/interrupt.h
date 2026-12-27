/* SPDX-License-Identifier: MPL-2.0 */
#ifndef LIBRARIES_INTERRUPT_H
#define LIBRARIES_INTERRUPT_H
/*
**	$VER: interrupt.h 2.0
**
**	Public definitions of "interrupt.library", version 2: Exec interrupt servers on the
**	lines of the interrupt controllers of a board, whichever controllers it has. See
**	Autodocs/interrupt.doc.
**
**	A driver asks devicetree.resource (or emu68-common's DT_ResolveInterrupt()) for an
**	interrupt of its node, which gives a controller's node and a specifier. Then:
**
**	    struct InterruptRoute route;
**
**	    if (ResolveInterrupt(controller, specifier, cells, &route) == INTERR_OK &&
**	        AddInterruptServer(route.ir_Number, route.ir_Flags, &server) == INTERR_OK)
**	    {
**	        ...
**	        RemInterruptServer(route.ir_Number, &server);
**	    }
**
**	A server is an Exec interrupt server (exec.library/AddIntServer): called with
**	is_Data in A1, it returns with the Z flag clear, D0 not 0, when the interrupt was
**	its device's, and with Z set when it was not. A line that rings and rings without
**	a server claiming it is taken for a storm and disabled (INT_STORM_LIMIT below).
**	The library does not link a server's struct Interrupt, so one may serve several
**	lines; its ln_Pri at the time of AddInterruptServer() orders the servers of a line.
**	What D0 holds at the call is the controller's business and nothing to rely on.
**
**	Version 1 of a library of this name is the PC's (AmigaPorts), with the calls of
**	gic400.library at -30 to -150 and its own up to -192. Version 2 has none of them, and
**	its own calls at these offsets: open the library with version 2.
*/

#ifndef EXEC_TYPES_H
#include <exec/types.h>
#endif

#ifndef EXEC_NODES_H
#include <exec/nodes.h>
#endif

#ifndef EXEC_INTERRUPTS_H
#include <exec/interrupts.h>
#endif

#ifndef UTILITY_TAGITEM_H
#include <utility/tagitem.h>
#endif

#define INTERRUPTNAME "interrupt.library"
#define INTERRUPT_VERSION 2
#ifdef __amigaos4__
#define INTERRUPT_INTERFACE "interrupt"
#endif

/*
 * Errors: the result of every call that returns a LONG. -1 to -8 have the values and
 * the meanings of gic400.library's GIC400_ERR_ codes.
 */
#define INTERR_OK 0
#define INTERR_NOT_READY (-1)	  /* the library or the controller has not started */
#define INTERR_BAD_NUMBER (-2)	  /* no controller has a line with this number */
#define INTERR_BAD_ARGUMENT (-3)  /* a NULL pointer, or a value the call does not take */
#define INTERR_NOT_ROUTABLE (-4)  /* the line cannot go to another CPU */
#define INTERR_REGISTERED (-5)	  /* the controller's node or numbers are in the list already */
#define INTERR_NOT_FOUND (-6)	  /* this server is not on this line; or the line has none, and is not enabled */
#define INTERR_NO_MEMORY (-7)
#define INTERR_DEVTREE (-8)		  /* the specifier is not one of this controller */
#define INTERR_NO_CONTROLLER (-9) /* nobody has registered a controller for this node */
#define INTERR_UNSUPPORTED (-10)  /* the controller cannot do this */
#define INTERR_TRIGGER (-11)	  /* the line has servers, and their trigger is another */
#define INTERR_BUSY (-12)		  /* the controller, or a message, still has servers on its lines */
#define INTERR_NO_MESSAGES (-13)  /* the controller has not that many messages free */

/*
 * The flags of a line: ir_Flags, and the flags of AddInterruptServer().
 */
#define INTF_EDGE (1UL << 0)	   /* the line rings on an edge; without it, while it is active */
#define INTF_ACTIVE_LOW (1UL << 1) /* the falling edge, or the low level */
#define INTF_UNCHECKED (1UL << 2)  /* the server's answer may be wrong: no storm guard on its line */

#define INTF_TRIGGER (INTF_EDGE | INTF_ACTIVE_LOW) /* what all servers of a line must agree on */

/* What ResolveInterrupt() answers: the number of the line for every other call, and how it rings. */
struct InterruptRoute
{
	ULONG ir_Number; /* the line's number in this library. Decided when its controller registers */
	ULONG ir_Flags;	 /* INTF_EDGE and INTF_ACTIVE_LOW, as the device tree states them */
};

/*
 * A message interrupt (MSI or MSI-X of PCI): a device raises it by writing a value to an address,
 * and a controller that takes such messages makes a line ring for each. AllocInterruptMessages()
 * fills in one structure a message. What a device is told is the address and the value; the
 * number and the flags are for AddInterruptServer(), as those of a struct InterruptRoute are.
 */
struct InterruptMessage
{
	ULONG im_Number;	  /* the message's line: its number in this library */
	ULONG im_Flags;		  /* INTF_ flags to add a server with */
	ULONG im_AddressHigh; /* the address as the device writes it (on PCI, a PCI bus address), bits 63 to 32, */
	ULONG im_AddressLow;  /* and bits 31 to 0; the bus's driver programs it into the device unchanged */
	ULONG im_Data;		  /* the value it writes */
};

/*
 * The flags of AllocInterruptMessages().
 *
 * INTMF_BLOCK: the messages are one block, as PCI's MSI needs it: all have the address of the
 * first, the values follow each other from the first's, and the first's value has its low bits
 * clear, as many as the count needs. The count is then a power of two up to
 * INT_MESSAGE_BLOCK_MAX. Without the flag each message stands alone, as MSI-X takes them.
 */
#define INTMF_BLOCK (1UL << 0)

#define INT_MESSAGE_BLOCK_MAX 32UL /* the most messages of one block: what MSI can ask for */

/*
 * The attributes of a line, for GetInterruptAttrsA() and SetInterruptAttrsA(). With Get, ti_Data
 * points to the ULONG that receives the value. A controller answers those its hardware has; both
 * calls return the number of tags answered.
 */
#define INTA_Dummy (TAG_USER + 0x494E5400)

#define INTA_Controller (INTA_Dummy + 1) /* G   the line's struct InterruptController */
#define INTA_Line (INTA_Dummy + 2)		 /* G   its number at that controller, from 0 */
#define INTA_Servers (INTA_Dummy + 3)	 /* G   how many servers it has */
#define INTA_Flags (INTA_Dummy + 4)		 /* G   INTF_ flags of its servers; 0 without one */
#define INTA_Enabled (INTA_Dummy + 5)	 /* GS  the controller lets it through. Set also ends a storm */
#define INTA_Pending (INTA_Dummy + 6)	 /* GS  it has rung and not been served. Set rings it by software */
#define INTA_Active (INTA_Dummy + 7)	 /* GS  it is being served */
#define INTA_Priority (INTA_Dummy + 8)	 /* GS  0 is the highest; the range is the controller's */
#define INTA_CPUs (INTA_Dummy + 9)		 /* GS  the CPUs it goes to, bit 0 the first */
#define INTA_Unclaimed (INTA_Dummy + 10) /* G   rings no server claimed, since the storm guard last looked */
#define INTA_Stormed (INTA_Dummy + 11)	 /* G   the storm guard has disabled it */

/*
 * The storm guard. A line that rings INT_STORM_LIMIT times within INT_STORM_WINDOW_US
 * microseconds without a server claiming it is disabled: its device was not cleared, and the
 * interrupt would come back for ever. INTA_Enabled gives the line back.
 */
#define INT_STORM_LIMIT 1000UL
#define INT_STORM_WINDOW_US 1000000UL

/*
 * A controller, for the module or driver that owns one.
 *
 * The functions of a controller are called with the registers named below, and only by the
 * library: a driver never calls them. Each gets a line as its number at the controller, from 0;
 * the library has checked that it is below ic_Lines. Who calls when:
 *
 *   - Startup, Shutdown, Retarget, AllocMessages and FreeMessage from a task, with the library
 *     locked: one at a time, over all controllers.
 *   - Decode from a task, with the library unlocked: several tasks may be in it at once.
 *   - GetAttr and SetAttr from a task or an interrupt, at any time, also while another function
 *     runs for the same line. They must not wait.
 *
 * A controller that takes message interrupts has AllocMessages and FreeMessage; every other
 * leaves both NULL. A message's line is one of the controller's lines, counted in ic_Lines, and
 * gets its servers through Startup, Retarget and Shutdown like any other.
 *
 * A line has a target: the struct Interrupt that the controller calls when the line rings. With
 * one server on the line the target is that server, so nothing of the library runs in between;
 * with more it is a routine of the library that calls each. The controller calls a target as
 * Exec calls an interrupt server:
 *
 *     A1 = is_Data, A5 = is_Code, A6 = SysBase; D0, D1, A0, A1, A5 and A6 may be changed
 *
 * and gets its answer in the Z flag: clear when a server claimed the interrupt.
 *
 * A controller on a line of another finds that other one, with ResolveInterrupt(), before it
 * registers. Startup may then ask for the line's number there, but must not be the first to
 * ask: ResolveInterrupt() loads the module of a controller nobody has registered, and the
 * library is locked while Startup runs.
 */
struct InterruptController;

/* Native AmigaOS 4 uses the PowerPC C calling convention. */
#ifdef __amigaos4__
#define INTC_REG(reg)
#else
#define INTC_REG(reg) __asm(reg)
#endif

struct InterruptControllerOps
{
	/*
	 * ico_Decode: for ResolveInterrupt(). Translate an interrupt specifier of the device tree, as
	 * a node that names this controller has it, into a line.
	 *
	 * @specifier holds @cells cells; what they mean is this controller's binding. The answer goes
	 * to @route: ir_Number the line, from 0 (the library adds ic_FirstNumber), ir_Flags INTF_EDGE
	 * and INTF_ACTIVE_LOW as the specifier states them. Nothing is changed at the hardware.
	 *
	 * Return: INTERR_OK, or INTERR_DEVTREE for a specifier that is not one of this controller's:
	 * the wrong count of cells, or values the binding does not have. A line beyond ic_Lines is
	 * refused by the library.
	 */
	LONG (*ico_Decode)(struct InterruptController *controller INTC_REG("a0"), CONST ULONG *specifier INTC_REG("a1"),
					   ULONG cells INTC_REG("d0"), struct InterruptRoute *route INTC_REG("a2"));
	/*
	 * ico_Startup: for AddInterruptServer(), when a line gets its first server. Set the trigger
	 * from @flags (INTF_EDGE, INTF_ACTIVE_LOW), keep @target as what the line calls when it rings
	 * (see above for how), and enable the line. INTF_UNCHECKED in @flags asks for no storm guard
	 * on the line, in a controller that has one.
	 *
	 * @target stays valid until Retarget names another or Shutdown ends the line. A controller on
	 * a line of another one adds its own server there now; it must not be the first to resolve
	 * that line (see above).
	 *
	 * Return: INTERR_OK, or the error that AddInterruptServer() then answers: INTERR_UNSUPPORTED
	 * for a trigger the hardware does not have, for one. With an error the line is as it was:
	 * disabled, without a target.
	 */
	LONG (*ico_Startup)(struct InterruptController *controller INTC_REG("a0"), ULONG line INTC_REG("d0"),
						ULONG flags INTC_REG("d1"), struct Interrupt *target INTC_REG("a1"));
	/*
	 * ico_Shutdown: for RemInterruptServer(), when a line's last server leaves. Disable the line
	 * and forget its target: the library frees what the target points to right after, so when
	 * this returns the line must not call it any more. It cannot fail.
	 */
	void (*ico_Shutdown)(struct InterruptController *controller INTC_REG("a0"), ULONG line INTC_REG("d0"));
	/*
	 * ico_Retarget: the servers of a line that runs have changed. Call @target from now on, in
	 * place of the one before, without disabling the line. The library calls this when a second
	 * server joins (@target is then its routine that calls each), when the last but one leaves
	 * (@target is the server that stays), and when a server with INTF_UNCHECKED joins.
	 *
	 * @flags are the line's again: the trigger is unchanged, INTF_UNCHECKED may be new. When
	 * this returns the line must not call the old target any more. It cannot fail.
	 */
	void (*ico_Retarget)(struct InterruptController *controller INTC_REG("a0"), ULONG line INTC_REG("d0"),
						 ULONG flags INTC_REG("d1"), struct Interrupt *target INTC_REG("a1"));
	/*
	 * ico_GetAttr: for GetInterruptAttrsA(). Read one attribute of a line into @value. @tag is
	 * one of INTA_Enabled, INTA_Pending, INTA_Active, INTA_Priority, INTA_CPUs, INTA_Unclaimed and
	 * INTA_Stormed, or a later one; the library answers INTA_Controller, INTA_Line, INTA_Servers
	 * and INTA_Flags itself.
	 *
	 * Return: TRUE, or FALSE with @value untouched for an attribute this controller does not
	 * have, or does not have for this line now.
	 */
	BOOL (*ico_GetAttr)(struct InterruptController *controller INTC_REG("a0"), ULONG line INTC_REG("d0"),
						ULONG tag INTC_REG("d1"), ULONG *value INTC_REG("a1"));
	/*
	 * ico_SetAttr: for SetInterruptAttrsA(), EnableInterrupt() and DisableInterrupt(). Set one
	 * attribute of a line to @value. @tag is one of those marked S in the list of INTA_ tags.
	 * INTA_Enabled, TRUE, arrives only for a line that has a server, and also gives back a line
	 * that the storm guard disabled.
	 *
	 * Return: TRUE, or FALSE with nothing changed for an attribute this controller does not have
	 * and for a value it does not take.
	 */
	BOOL (*ico_SetAttr)(struct InterruptController *controller INTC_REG("a0"), ULONG line INTC_REG("d0"),
						ULONG tag INTC_REG("d1"), ULONG value INTC_REG("d2"));
	/*
	 * ico_AllocMessages: for AllocInterruptMessages(). Set @count free messages aside and
	 * describe each in @messages: im_Number its line, from 0 (the library adds ic_FirstNumber),
	 * im_Flags the INTF_ flags to add a server with, the address and the value as the device
	 * writes them. The lines stay disabled: each gets its server through Startup later.
	 *
	 * @flags are INTMF_ flags. With INTMF_BLOCK the messages are one block as that flag defines
	 * it, and the library has checked that @count is a power of two up to INT_MESSAGE_BLOCK_MAX.
	 *
	 * Return: INTERR_OK, or INTERR_NO_MESSAGES when fewer are free or no block fits. All or
	 * none: with an error no message is set aside. NULL in a controller without messages.
	 */
	LONG (*ico_AllocMessages)(struct InterruptController *controller INTC_REG("a0"), ULONG count INTC_REG("d0"),
							  ULONG flags INTC_REG("d1"), struct InterruptMessage *messages INTC_REG("a1"));
	/*
	 * ico_FreeMessage: for FreeInterruptMessages(), once a message. Mark the message of @line
	 * free again. The library has checked that the line has no server, so it is disabled. It
	 * cannot fail. NULL in a controller without messages.
	 */
	void (*ico_FreeMessage)(struct InterruptController *controller INTC_REG("a0"), ULONG line INTC_REG("d0"));
};

#undef INTC_REG

#define INTC_ANY_NUMBER 0xFFFFFFFFUL /* ic_FirstNumber: let the library choose */
#define INTC_FIRST_FREE_NUMBER 1024UL /* where the numbers it chooses start */

struct InterruptController
{
	struct Node ic_Node;						  /* ln_Name: the controller's name, for people. The library links it */
	APTR ic_Key;								  /* its node in the device tree: what ResolveInterrupt() looks for */
	ULONG ic_Lines;								  /* how many lines it has */
	ULONG ic_FirstNumber;						  /* the number of line 0. In: the one wanted, or INTC_ANY_NUMBER */
	const struct InterruptControllerOps *ic_Ops; /* its functions; the first six are there, the two for messages may be NULL */
	APTR ic_Data;								  /* the owner's */
	APTR ic_Private;							  /* the library's */
};

#endif /* LIBRARIES_INTERRUPT_H */
