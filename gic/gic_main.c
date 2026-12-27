// SPDX-License-Identifier: MPL-2.0
/*
 * gic_main.c - gic-400.intc as a module: the resident tag, the library's own four vectors and
 * the table of gic400.library's calls. From emu68-gic400-library, under its MPL-2.0 option.
 *
 * The module takes over the GIC when it starts, as gic400.library did. It registers the GIC
 * with interrupt.library when it is first opened, by that library for a driver, or by the
 * gic400.library of this component for a driver of the old calls. So it does not matter which
 * of the three starts first.
 */
#include <exec/memory.h>
#include <exec/resident.h>

#include "gic.h"

#include <debug.h>

LONG __attribute__((used, section(".text.entry"))) doNotExecute(void);

/**
 * doNotExecute() - What runs when somebody starts the file as a program: the first code of the module.
 *
 * Return: -1.
 */
LONG __attribute__((used, section(".text.entry"))) doNotExecute(void)
{
	return -1;
}

extern const UBYTE endOfCode;
static const char libraryName[] = LIBRARY_NAME;
static const char libraryIdString[] = LIBRARY_IDSTRING;
static const APTR initTable[4];

const struct Resident gicResident __attribute__((used, section(".text.modhdr"))) = {
	RTC_MATCHWORD,
	(struct Resident *)&gicResident,
	(APTR)&endOfCode,
	RTF_AUTOINIT | RTF_COLDSTART,
	LIBRARY_VERSION,
	NT_LIBRARY,
	LIBRARY_PRIORITY,
	(APTR)&libraryName,
	(APTR)&libraryIdString,
	(APTR)initTable,
};

/**
 * free_base() - Give back the memory MakeLibrary() allocated for a base.
 * @gicBase: the base. The block holds the function table below it and the data above.
 */
static void free_base(struct GicBase *gicBase)
{
	struct ExecBase *SysBase = gicBase->sysBase;

	FreeMem((UBYTE *)gicBase - gicBase->libNode.lib_NegSize,
			(ULONG)gicBase->libNode.lib_NegSize + gicBase->libNode.lib_PosSize);
}

/**
 * other_driver_runs() - Look for another driver of the GIC in exec's list.
 * @SysBase: exec.library.
 *
 * Each driver takes over the whole GIC when it starts: it takes every line off the 68k's CPU
 * and puts a dispatcher of its own on level 6. So a second one must not start, or the first
 * one's drivers get no interrupts any more. There are two kinds:
 *
 *   - Another copy of this module. LibInit() asks before exec adds this copy to its list, so
 *     a node of this name is always another one: typically Emu68's own, when this copy comes
 *     from a Kickstart image or was started by hand.
 *   - A gic400.library below GIC400_FORWARDER_VERSION, which drives the GIC itself: Emu68's
 *     own, typically, when this module comes from a disk. From that version on the name is the
 *     forwarder's, which touches no hardware.
 *
 * Return: TRUE if one is there.
 */
static BOOL other_driver_runs(struct ExecBase *SysBase)
{
	Forbid();
	const struct Library *copy = (const struct Library *)FindName(&SysBase->LibList, (CONST_STRPTR)libraryName);
	const struct Library *gic400 = (const struct Library *)FindName(&SysBase->LibList, (CONST_STRPTR)GIC400_LIBRARY_NAME);
	BOOL copyRuns = copy != NULL;
	BOOL oldDriverRuns = gic400 != NULL && gic400->lib_Version < GIC400_FORWARDER_VERSION;
	Permit();

	return copyRuns || oldDriverRuns;
}

/**
 * LibInit() - Set up the base and take over the GIC.
 * @library: the base MakeLibrary() built (D0).
 * @segList: the segment list, 0 for a copy in ROM (A0).
 * @SysBase: exec.library (A6).
 *
 * Return: @library, or NULL when another driver of the GIC runs or the tree has no GIC.
 */
static struct Library *LibInit(struct Library *library asm("d0"), ULONG segList asm("a0"),
							   struct ExecBase *SysBase asm("a6"))
{
	struct GicBase *gicBase = (struct GicBase *)library;

	gicBase->segList = segList;
	gicBase->sysBase = SysBase;
	gicBase->libNode.lib_Revision = (UWORD)LIBRARY_REVISION;
	InitSemaphore(&gicBase->openLock);

	/* Before any access to the hardware */
	if (other_driver_runs(SysBase))
	{
		Kprintf("[gic] another copy, or a gic400.library below version %ld, drives the GIC: this one does not start\n",
				(LONG)GIC400_FORWARDER_VERSION);
		free_base(gicBase);
		return NULL;
	}
	if (gic_init(gicBase) != INTERR_OK)
	{
		free_base(gicBase);
		return NULL;
	}
	return library;
}

/**
 * ensure_registered() - Register the GIC with interrupt.library, unless an earlier open has.
 * @gicBase: module base, its openLock held.
 *
 * interruptBase says which it is: it is set from the open that registered the GIC on, and
 * NULL before. After a failure it is NULL again, so the next open tries once more.
 *
 * Return: TRUE if the GIC is registered; FALSE without interrupt.library, or when that refuses
 * the GIC.
 */
static BOOL ensure_registered(struct GicBase *gicBase)
{
	struct ExecBase *SysBase = gicBase->sysBase;

	if (gicBase->interruptBase != NULL)
		return TRUE;

	gicBase->interruptBase = OpenLibrary((CONST_STRPTR)INTERRUPTNAME, INTERRUPT_VERSION);
	if (gicBase->interruptBase == NULL)
		return FALSE;

	if (gic_register(gicBase) != INTERR_OK)
	{
		CloseLibrary(gicBase->interruptBase);
		gicBase->interruptBase = NULL;
		return FALSE;
	}
	return TRUE;
}

/**
 * LibOpen() - Count an opener; the first registers the GIC with interrupt.library.
 * @version: the version asked for, which exec has checked (D0).
 * @gicBase: module base (A6).
 *
 * Return: @gicBase, or NULL, with no opener counted, if the GIC cannot be registered.
 */
static struct GicBase *LibOpen(ULONG version asm("d0"), struct GicBase *gicBase asm("a6"))
{
	struct ExecBase *SysBase = gicBase->sysBase;

	(void)version;
	/* Exec calls this under Forbid(), which OpenLibrary() breaks if it has to load. The
	 * semaphore makes a second opener wait until the first has registered the GIC */
	ObtainSemaphore(&gicBase->openLock);
	BOOL registered = ensure_registered(gicBase);
	if (registered)
		gicBase->libNode.lib_OpenCnt++;
	ReleaseSemaphore(&gicBase->openLock);

	return registered ? gicBase : NULL;
}

/**
 * LibClose() - Count a closer.
 * @gicBase: module base (A6).
 *
 * Return: 0: the module stays, see LibExpunge().
 */
static ULONG LibClose(struct GicBase *gicBase asm("a6"))
{
	gicBase->libNode.lib_OpenCnt--;
	return 0;
}

/**
 * LibExpunge() - Refuse to leave memory.
 * @gicBase: module base (A6).
 *
 * The GIC is shared with Emu68, which takes interrupts of its own through it, so it is never
 * shut down; and a copy that Emu68 started could not come back, as it is not on exec's list
 * of residents.
 *
 * Return: 0, nothing to unload.
 */
static ULONG LibExpunge(struct GicBase *gicBase asm("a6"))
{
	(void)gicBase;
	return 0;
}

/**
 * LibReserved() - Answer exec's reserved vector.
 *
 * Return: 0.
 */
static ULONG LibReserved(void)
{
	return 0;
}

/* -30 to -150: gic400.library's calls, in its order */
static const APTR funcTable[] = {
	(APTR)LibOpen,			 (APTR)LibClose,		  (APTR)LibExpunge,		   (APTR)LibReserved,
	(APTR)AddIntServerEx,	 (APTR)RemIntServerEx,	  (APTR)GetIntStatus,	   (APTR)EnableInt,
	(APTR)DisableInt,		 (APTR)SetIntPriority,	  (APTR)GetIntPriority,	   (APTR)SetIntTriggerEdge,
	(APTR)SetIntTriggerLevel, (APTR)RouteIntToCpu,	  (APTR)UnrouteIntFromCpu, (APTR)QueryIntRoute,
	(APTR)SetIntPending,	 (APTR)ClearIntPending,	  (APTR)SetIntActive,	   (APTR)ClearIntActive,
	(APTR)SetPriorityMask,	 (APTR)GetPriorityMask,	  (APTR)GetRunningPriority, (APTR)GetHighestPending,
	(APTR)GetControllerInfo, (APTR)-1,
};

static const APTR initTable[4] = {
	(APTR)sizeof(struct GicBase),
	(APTR)funcTable,
	NULL,
	(APTR)LibInit,
};
