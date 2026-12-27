// SPDX-License-Identifier: MPL-2.0
/*
 * main.c - interrupt.library as a module: the resident tag, the library's own four vectors and
 * the table of its calls.
 *
 * The library has no hardware of its own, so it starts on every machine and at any place in the
 * order of the modules. It never leaves memory: controllers and drivers keep pointers into it.
 */
#include <exec/memory.h>
#include <exec/resident.h>

#include "interrupt_private.h"

#include <minlist.h>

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

const struct Resident interruptResident __attribute__((used, section(".text.modhdr"))) = {
	RTC_MATCHWORD,
	(struct Resident *)&interruptResident,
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
 * LibInit() - Set up the base.
 * @library: the base MakeLibrary() built (D0).
 * @segList: the segment list, 0 for a copy in ROM (A0).
 * @SysBase: exec.library (A6).
 *
 * Return: @library.
 */
static struct Library *LibInit(struct Library *library asm("d0"), ULONG segList asm("a0"),
							   struct ExecBase *SysBase asm("a6"))
{
	struct InterruptBase *base = (struct InterruptBase *)library;

	base->segList = segList;
	base->sysBase = SysBase;
	base->libNode.lib_Revision = (UWORD)LIBRARY_REVISION;
	base->nextNumber = INTC_FIRST_FREE_NUMBER;
	InitSemaphore(&base->lock);
	_NewMinList(&base->controllers);
	return library;
}

/**
 * LibOpen() - Count an opener.
 * @version: the version asked for, which exec has checked (D0).
 * @base: library base (A6).
 *
 * Return: @base.
 */
static struct InterruptBase *LibOpen(ULONG version asm("d0"), struct InterruptBase *base asm("a6"))
{
	(void)version;
	base->libNode.lib_OpenCnt++;
	return base;
}

/**
 * LibClose() - Count a closer.
 * @base: library base (A6).
 *
 * Return: 0: the library stays, see LibExpunge().
 */
static ULONG LibClose(struct InterruptBase *base asm("a6"))
{
	base->libNode.lib_OpenCnt--;
	return 0;
}

/**
 * LibExpunge() - Refuse to leave memory.
 * @base: library base (A6).
 *
 * A controller's module opens the library once and keeps it, and a controller's lines point at
 * the library's routine for shared lines. A copy that Emu68 started could not come back either:
 * it is not on exec's list of residents.
 *
 * Return: 0, nothing to unload.
 */
static ULONG LibExpunge(struct InterruptBase *base asm("a6"))
{
	(void)base;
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

static const APTR funcTable[] = {
	(APTR)LibOpen,
	(APTR)LibClose,
	(APTR)LibExpunge,
	(APTR)LibReserved,
	/* -30 */
	(APTR)LibResolveInterrupt,
	(APTR)LibAddInterruptServer,
	(APTR)LibRemInterruptServer,
	(APTR)LibEnableInterrupt,
	(APTR)LibDisableInterrupt,
	(APTR)LibGetInterruptAttrsA,
	(APTR)LibSetInterruptAttrsA,
	(APTR)LibNextInterruptController,
	(APTR)LibAddInterruptController,
	(APTR)LibRemInterruptController,
	(APTR)LibAllocInterruptMessages,
	(APTR)LibFreeInterruptMessages,
	(APTR)-1,
};

static const APTR initTable[4] = {
	(APTR)sizeof(struct InterruptBase),
	(APTR)funcTable,
	NULL,
	(APTR)LibInit,
};
