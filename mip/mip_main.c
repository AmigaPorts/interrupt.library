// SPDX-License-Identifier: MPL-2.0
/*
 * mip_main.c - bcm2712-mip.intc as a module: the resident tag and the library's own four vectors. It
 * has no calls of its own: interrupt.library opens it for a "brcm,bcm2712-mip" node and finds the
 * controllers it registered.
 */
#include <exec/memory.h>
#include <exec/resident.h>

#include "mip.h"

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

const struct Resident mipResident __attribute__((used, section(".text.modhdr"))) = {
	RTC_MATCHWORD,
	(struct Resident *)&mipResident,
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
 * LibInit() - Set up the base. No hardware is touched before the first open.
 * @library: the base MakeLibrary() built (D0).
 * @segList: the segment list, 0 for a copy in ROM (A0).
 * @SysBase: exec.library (A6).
 *
 * Return: @library.
 */
static struct Library *LibInit(struct Library *library asm("d0"), ULONG segList asm("a0"),
							   struct ExecBase *SysBase asm("a6"))
{
	struct MipBase *base = (struct MipBase *)library;

	base->segList = segList;
	base->sysBase = SysBase;
	base->libNode.lib_Revision = (UWORD)LIBRARY_REVISION;
	InitSemaphore(&base->openLock);
	return library;
}

/**
 * register_missing() - Register the free MIP blocks of the tree that have no controller yet.
 * @base: module base, its openLock held.
 *
 * The first open registers what it can. Each later one tries again what is left, as a failure
 * can pass: memory, or a module of the controller above that was not there yet. A block that
 * cannot be registered is no error here: interrupt.library sees for itself whether the open
 * brought the controller it wants.
 *
 * Return: TRUE, however many were registered; FALSE without interrupt.library.
 */
static BOOL register_missing(struct MipBase *base)
{
	struct ExecBase *SysBase = base->sysBase;

	if (base->interruptBase == NULL)
		base->interruptBase = OpenLibrary((CONST_STRPTR)INTERRUPTNAME, INTERRUPT_VERSION);
	if (base->interruptBase == NULL)
		return FALSE;

	/* Registering asks for the controller above, and a broken tree can name this module's own
	 * node there. That opens the module again, from within this call and in the same task, so
	 * the semaphore does not stop it: the inner open must not start over */
	if (base->registering)
		return TRUE;

	base->registering = TRUE;
	mip_register_all(base);
	base->registering = FALSE;
	return TRUE;
}

/**
 * LibOpen() - Count an opener, and register the free MIP blocks of the tree that have no controller yet.
 * @version: the version asked for, which exec has checked (D0).
 * @base: module base (A6).
 *
 * Return: @base, or NULL, with no opener counted, without interrupt.library.
 */
static struct MipBase *LibOpen(ULONG version asm("d0"), struct MipBase *base asm("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	(void)version;
	/* Exec calls this under Forbid(), which OpenLibrary() breaks if it has to load. The
	 * semaphore makes a second opener wait until the first has registered what it can */
	ObtainSemaphore(&base->openLock);
	BOOL ready = register_missing(base);
	if (ready)
		base->libNode.lib_OpenCnt++;
	ReleaseSemaphore(&base->openLock);

	return ready ? base : NULL;
}

/**
 * LibClose() - Count a closer.
 * @base: module base (A6).
 *
 * Return: 0: the module stays, see LibExpunge().
 */
static ULONG LibClose(struct MipBase *base asm("a6"))
{
	base->libNode.lib_OpenCnt--;
	return 0;
}

/**
 * LibExpunge() - Refuse to leave memory.
 * @base: module base (A6).
 *
 * interrupt.library keeps the controllers this module registered.
 *
 * Return: 0, nothing to unload.
 */
static ULONG LibExpunge(struct MipBase *base asm("a6"))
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
	(APTR)LibOpen, (APTR)LibClose, (APTR)LibExpunge, (APTR)LibReserved, (APTR)-1,
};

static const APTR initTable[4] = {
	(APTR)sizeof(struct MipBase),
	(APTR)funcTable,
	NULL,
	(APTR)LibInit,
};
