// SPDX-License-Identifier: MPL-2.0
/*
 * forwarder.c - gic400.library, version 2: the name older drivers open, with nothing behind it
 * but a jump for each of its 21 calls to the same offset of gic-400.intc, the GIC's driver.
 *
 * Only a driver's setup calls pass through here. A server it adds sits in the GIC driver's
 * table like any other, and is called from there.
 *
 * An older gic400.library, which drives the GIC itself, does not start beside this one: it
 * looks for its own name in exec's list first.
 */
#include <stddef.h>

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/libraries.h>
#include <exec/resident.h>

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* a local in every function, from base->sysBase */

#ifdef __INTELLISENSE__
#include <clib/exec_protos.h>
#else
#include <proto/exec.h>
#endif

/* These come from CMake */
#if !defined(LIBRARY_NAME) || !defined(LIBRARY_IDSTRING) || !defined(LIBRARY_VERSION) || !defined(LIBRARY_REVISION)
#error "LIBRARY_NAME, LIBRARY_IDSTRING, LIBRARY_VERSION and LIBRARY_REVISION come from CMake"
#endif

/* Above every driver that opens an interrupt library when it starts: Emu68's SD driver is at 20.
 * gic400.library 1.x had this priority */
#define LIBRARY_PRIORITY 126

#define TARGET_NAME "gic-400.intc" /* where the calls go */
#define GIC400_CALLS 21u		   /* -30 to -150 */
#define FIRST_CALL_OFFSET 30	   /* of the first call below a library base */
#define CALL_OFFSET_STEP 6		   /* from one call to the next */
#define STUB_BYTES 8u			   /* movea.l d16(a6),a6 and jmp d16(a6) */

struct ForwarderBase
{
	struct Library libNode;
	ULONG segList;			  /* the segment list; 0 for a copy in ROM */
	struct ExecBase *sysBase; /* from LibInit()'s A6 */
	struct Library *target;	  /* gic-400.intc; the stubs load it. NULL before the first open */
};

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

const struct Resident forwarderResident __attribute__((used, section(".text.modhdr"))) = {
	RTC_MATCHWORD,
	(struct Resident *)&forwarderResident,
	(APTR)&endOfCode,
	RTF_AUTOINIT | RTF_COLDSTART,
	LIBRARY_VERSION,
	NT_LIBRARY,
	LIBRARY_PRIORITY,
	(APTR)&libraryName,
	(APTR)&libraryIdString,
	(APTR)initTable,
};

/*
 * forward_stubs: GIC400_CALLS stubs of STUB_BYTES each. Stub n replaces A6, this library's
 * base, by the target's and jumps to the target's call n; every other register is the
 * caller's.
 */
extern const UBYTE forward_stubs[GIC400_CALLS * STUB_BYTES];

#ifndef __INTELLISENSE__ /* no file-scope extended asm there */
__asm__(
	"	.text\n"
	"	.even\n"
	"	.globl	_forward_stubs\n"
	"_forward_stubs:\n"
	"	.set	forward_lvo, -%c[first]\n"
	"	.rept	%c[calls]\n"
	"	movea.l	%c[target](%%a6),%%a6\n"
	"	jmp	forward_lvo(%%a6)\n"
	"	.set	forward_lvo, forward_lvo-%c[step]\n"
	"	.endr\n"
	:
	: [target] "i"(offsetof(struct ForwarderBase, target)),
	  [first] "i"(FIRST_CALL_OFFSET),
	  [step] "i"(CALL_OFFSET_STEP),
	  [calls] "i"(GIC400_CALLS));
#endif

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
	struct ForwarderBase *base = (struct ForwarderBase *)library;

	base->segList = segList;
	base->sysBase = SysBase;
	base->libNode.lib_Revision = (UWORD)LIBRARY_REVISION;
	return library;
}

/**
 * LibOpen() - Count an opener; the first opens the GIC's driver, which stays open.
 * @version: the version asked for, which exec has checked (D0).
 * @base: library base (A6).
 *
 * Return: @base, or NULL where the GIC's driver does not start: a machine without a GIC, or
 * without interrupt.library.
 */
static struct ForwarderBase *LibOpen(ULONG version asm("d0"), struct ForwarderBase *base asm("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	(void)version;
	/* Two tasks that open at once may both get here; the second open of the target only counts */
	if (base->target == NULL)
	{
		struct Library *target = OpenLibrary((CONST_STRPTR)TARGET_NAME, 0);

		if (target == NULL)
			return NULL;
		base->target = target;
	}
	base->libNode.lib_OpenCnt++;
	return base;
}

/**
 * LibClose() - Count a closer.
 * @base: library base (A6).
 *
 * Return: 0: the library stays, see LibExpunge().
 */
static ULONG LibClose(struct ForwarderBase *base asm("a6"))
{
	base->libNode.lib_OpenCnt--;
	return 0;
}

/**
 * LibExpunge() - Refuse to leave memory.
 * @base: library base (A6).
 *
 * While it is in exec's list, no older gic400.library starts and takes the GIC from its driver.
 *
 * Return: 0, nothing to unload.
 */
static ULONG LibExpunge(struct ForwarderBase *base asm("a6"))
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

#define STUB(call) ((APTR)(forward_stubs + (call) * STUB_BYTES))

static const APTR funcTable[] = {
	(APTR)LibOpen, (APTR)LibClose, (APTR)LibExpunge, (APTR)LibReserved,
	STUB(0),  STUB(1),	STUB(2),  STUB(3),	STUB(4),  STUB(5),	STUB(6),
	STUB(7),  STUB(8),	STUB(9),  STUB(10), STUB(11), STUB(12), STUB(13),
	STUB(14), STUB(15), STUB(16), STUB(17), STUB(18), STUB(19), STUB(20),
	(APTR)-1,
};

_Static_assert(sizeof(funcTable) / sizeof(funcTable[0]) == 4 + GIC400_CALLS + 1, "one stub for each call");

static const APTR initTable[4] = {
	(APTR)sizeof(struct ForwarderBase),
	(APTR)funcTable,
	NULL,
	(APTR)LibInit,
};
