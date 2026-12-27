// SPDX-License-Identifier: MPL-2.0
/*
 * loader.c - what LogicInterrupt adds to the harness's fake exec so that the modules start as
 * they do on an Amiga: OpenLibrary() builds a module's base from its resident tag, as exec's
 * InitResident() does for RTF_AUTOINIT, and calls its vectors. A module's sources are linked
 * into the program as they are; only the tag leads to its code.
 *
 * Also here: FindName() for the search of an old gic400.library, AddIntServer(), which keeps
 * the GIC's dispatcher for the test to call, and a count of the memory the modules hold.
 */
#include <stddef.h>
#include <string.h>

#include <exec/execbase.h>
#include <exec/interrupts.h>
#include <exec/memory.h>
#include <exec/resident.h>
#include <hardware/intbits.h>
#include <proto/exec.h>

#include <emu68test/logic.h>

#include "model.h"

enum LoaderLvo
{
	LVO_DISABLE = -120,
	LVO_ADD_INT_SERVER = -168,
	LVO_ALLOC_MEM = -198,
	LVO_FREE_MEM = -210,
	LVO_FIND_NAME = -276,
	LVO_CLOSE_LIBRARY = -414,
	LVO_OPEN_LIBRARY = -552,
};

#define LVO_OPEN (-6)	/* a library's own vectors */
#define LVO_CLOSE (-12)
#define VECTOR_BYTES 6u
#define OPCODE_JMP_ABSOLUTE 0x4EF9u
#define OLD_GIC400_VERSION 1u
#define OLD_GIC400_NAME "gic400.library"

extern const struct Resident interruptResident;
extern const struct Resident gicResident;
extern const struct Resident rp1Resident;
extern const struct Resident mipResident;
extern const struct Resident forwarderResident;

const UBYTE endOfCode = 0; /* a module's linker script defines it otherwise */

/* One vector of a library's jump table. */
struct Vector
{
	UWORD opcode; /* OPCODE_JMP_ABSOLUTE */
	APTR target;  /* the function */
} __attribute__((packed));

/* What RTF_AUTOINIT's rt_Init points to. */
struct AutoInit
{
	ULONG baseBytes;	   /* the size of the base */
	const APTR *functions; /* the vectors, ended by -1 */
	APTR structure;		   /* for InitStruct(); the modules have none */
	APTR init;			   /* called with the base in D0, the segment list in A0, exec in A6 */
};

/* A module the program holds. */
struct Module
{
	const struct Resident *resident;
	struct Library *base; /* NULL before its first open */
	BOOL missing;		  /* OpenLibrary() does not find it */
};

static struct Module modules[] = {
	{&interruptResident, NULL, FALSE},
	{&gicResident, NULL, FALSE},
	{&rp1Resident, NULL, FALSE},
	{&mipResident, NULL, FALSE},
	{&forwarderResident, NULL, FALSE},
};

static struct Library oldGic400;	/* a gic400.library that drives the GIC itself */
static BOOL oldGic400Runs;
static struct Interrupt *exterServer; /* what AddIntServer() got for INTB_EXTER */
static ULONG heldBytes;				  /* the modules' bases, and what the modules allocated */

typedef struct Library *(*InitFunction)(struct Library *base asm("d0"), ULONG segList asm("a0"),
										struct ExecBase *sysBase asm("a6"));
typedef struct Library *(*OpenFunction)(ULONG version asm("d0"), struct Library *base asm("a6"));
typedef ULONG (*CloseFunction)(struct Library *base asm("a6"));
typedef APTR (*AllocMemFunction)(ULONG size asm("d0"), ULONG requirements asm("d1"));
typedef void (*FreeMemFunction)(APTR memory asm("a1"), ULONG size asm("d0"));

/* The harness's own two, which the counting ones here call. */
static AllocMemFunction harnessAllocMem;
static void (*harnessDisable)(void);
static ULONG disables; /* the calls of Disable() since loader_disables() */
static FreeMemFunction harnessFreeMem;

/* The allocations that succeed before one fails: loader_fail_after(). 0: none is to fail. */
static ULONG allocationsBeforeFailure;

/**
 * module_find() - Find a module by its name.
 * @name: the name, as a caller of OpenLibrary() gives it.
 *
 * Return: the module, or NULL.
 */
static struct Module *module_find(const char *name)
{
	for (ULONG index = 0; index < LOGIC_COUNT_OF(modules); index++)
	{
		if (strcmp((const char *)modules[index].resident->rt_Name, name) == 0)
			return &modules[index];
	}
	return NULL;
}

/**
 * module_start() - Build a module's base and call its init function.
 * @module: the module, not started yet.
 *
 * The base's memory is exec's own, as a module frees it itself when it does not start.
 *
 * Return: the base, or NULL when there is no memory or the module refuses.
 */
static struct Library *module_start(const struct Module *module)
{
	const struct Resident *resident = module->resident;
	const struct AutoInit *init = resident->rt_Init;
	ULONG count = 0;

	while (init->functions[count] != (APTR)-1)
		count++;

	ULONG tableBytes = count * VECTOR_BYTES;
	UBYTE *memory = AllocMem(tableBytes + init->baseBytes, MEMF_PUBLIC | MEMF_CLEAR);
	if (memory == NULL)
		return NULL;
	heldBytes += tableBytes + init->baseBytes;

	struct Library *base = (struct Library *)(memory + tableBytes);
	for (ULONG index = 0; index < count; index++)
	{
		struct Vector *vector = (struct Vector *)((UBYTE *)base - (index + 1) * VECTOR_BYTES);

		vector->opcode = OPCODE_JMP_ABSOLUTE;
		vector->target = init->functions[index];
	}
	CacheClearU();
	base->lib_Node.ln_Type = NT_LIBRARY;
	base->lib_Node.ln_Name = (char *)resident->rt_Name;
	base->lib_NegSize = (UWORD)tableBytes;
	base->lib_PosSize = (UWORD)init->baseBytes;
	base->lib_Version = resident->rt_Version;
	base->lib_IdString = (APTR)resident->rt_IdString;
	return ((InitFunction)init->init)(base, 0, logic_exec());
}

/**
 * stub_open_library() - OpenLibrary(): start the module at its first open, and call its open vector.
 * @name: the library's name.
 * @version: the lowest version wanted.
 *
 * Return: the base, or NULL.
 */
static struct Library *stub_open_library(CONST_STRPTR name asm("a1"), ULONG version asm("d0"))
{
	struct Module *module = module_find((const char *)name);

	/* A library in exec's list is the one an opener gets */
	if (oldGic400Runs && strcmp((const char *)name, OLD_GIC400_NAME) == 0)
		return &oldGic400;
	if (module == NULL || module->missing)
		return NULL;
	if (module->base == NULL)
		module->base = module_start(module);
	if (module->base == NULL || module->base->lib_Version < version)
		return NULL;
	return ((OpenFunction)((UBYTE *)module->base + LVO_OPEN))(version, module->base);
}

/**
 * stub_close_library() - CloseLibrary(): call the close vector.
 * @library: the base.
 */
static void stub_close_library(struct Library *library asm("a1"))
{
	if (library != NULL)
		((CloseFunction)((UBYTE *)library + LVO_CLOSE))(library);
}

/**
 * stub_find_name() - FindName(), for libraries alone: the modules started, and the old gic400.library.
 * @list: exec's list, which the program does not keep.
 * @name: the name.
 *
 * Return: the base, or NULL.
 */
static struct Node *stub_find_name(struct List *list asm("a0"), CONST_STRPTR name asm("a1"))
{
	const struct Module *module = module_find((const char *)name);

	(void)list;
	if (oldGic400Runs && strcmp((const char *)name, OLD_GIC400_NAME) == 0)
		return &oldGic400.lib_Node;
	if (module != NULL && module->base != NULL)
		return &module->base->lib_Node;
	return NULL;
}

/**
 * stub_add_int_server() - AddIntServer(): keep the server of the level the GIC rings on.
 * @number: the interrupt.
 * @server: the server.
 */
static void stub_add_int_server(ULONG number asm("d0"), struct Interrupt *server asm("a1"))
{
	if (number == INTB_EXTER)
		exterServer = server;
}

/**
 * stub_alloc_mem() - AllocMem() for the modules, counted.
 * @size: the size.
 * @requirements: the MEMF_ flags.
 *
 * Return: the memory, or NULL.
 */
static APTR stub_alloc_mem(ULONG size asm("d0"), ULONG requirements asm("d1"))
{
	APTR memory = harnessAllocMem(size, requirements);

	if (memory != NULL)
		heldBytes += size;
	if (allocationsBeforeFailure != 0 && --allocationsBeforeFailure == 0)
		logic_fail_allocations(1);
	return memory;
}

/**
 * stub_free_mem() - FreeMem() for the modules, counted.
 * @memory: the memory.
 * @size: its size.
 */
static void stub_free_mem(APTR memory asm("a1"), ULONG size asm("d0"))
{
	heldBytes -= size;
	harnessFreeMem(memory, size);
}

/**
 * stub_disable() - Disable() for the modules, counted: on an Amiga each one is a write on its bus.
 */
static void stub_disable(void)
{
	disables++;
	harnessDisable();
}

static const struct FakeFunction functions[] = {
	{LVO_DISABLE, (APTR)stub_disable},
	{LVO_OPEN_LIBRARY, (APTR)stub_open_library},
	{LVO_CLOSE_LIBRARY, (APTR)stub_close_library},
	{LVO_FIND_NAME, (APTR)stub_find_name},
	{LVO_ADD_INT_SERVER, (APTR)stub_add_int_server},
	{LVO_ALLOC_MEM, (APTR)stub_alloc_mem},
	{LVO_FREE_MEM, (APTR)stub_free_mem},
};

/**
 * exec_function() - Read which function an entry of the fake exec's jump table leads to.
 * @lvo: the entry's offset.
 *
 * Return: the function.
 */
static APTR exec_function(LONG lvo)
{
	return ((const struct Vector *)((const UBYTE *)logic_exec() + lvo))->target;
}

/**
 * loader_install() - Add this file's functions to the fake exec.
 */
void loader_install(void)
{
	harnessAllocMem = (AllocMemFunction)exec_function(LVO_ALLOC_MEM);
	harnessFreeMem = (FreeMemFunction)exec_function(LVO_FREE_MEM);
	harnessDisable = (void (*)(void))exec_function(LVO_DISABLE);
	fake_library_model((struct Library *)logic_exec(), functions, LOGIC_COUNT_OF(functions));
}

/**
 * loader_disables() - Count the calls of Disable() since this was called last.
 *
 * Return: how many there were.
 */
ULONG loader_disables(void)
{
	ULONG count = disables;

	disables = 0;
	return count;
}

/**
 * loader_fail_after() - Have one allocation of the modules fail, but not the next.
 * @count: how many succeed before it, at least 1.
 */
void loader_fail_after(ULONG count)
{
	allocationsBeforeFailure = count;
}

/**
 * loader_missing() - Have OpenLibrary() fail for a module.
 * @name: its name.
 */
void loader_missing(const char *name)
{
	struct Module *module = module_find(name);

	if (module != NULL)
		module->missing = TRUE;
}

/**
 * loader_second_copy() - Start a second copy of a module that runs, as a second resident tag of its name would.
 * @name: the module's name.
 *
 * The copy is not kept: a module that refuses has freed its base itself.
 *
 * Return: TRUE if the copy started; FALSE if it refused, or the module does not run.
 */
BOOL loader_second_copy(const char *name)
{
	const struct Module *module = module_find(name);

	return module != NULL && module->base != NULL && module_start(module) != NULL;
}

/**
 * loader_old_gic400() - Put a gic400.library of version 1 into exec's list, where openers find it.
 */
void loader_old_gic400(void)
{
	oldGic400.lib_Version = OLD_GIC400_VERSION;
	oldGic400Runs = TRUE;
}

/**
 * loader_open() - Open a library as a program does.
 * @name: its name.
 * @version: the lowest version wanted.
 *
 * Return: the base, or NULL.
 */
struct Library *loader_open(const char *name, ULONG version)
{
	return stub_open_library((CONST_STRPTR)name, version);
}

/**
 * loader_base() - Give the base of a module without opening it.
 * @name: its name.
 *
 * Return: the base, or NULL when it has not started.
 */
struct Library *loader_base(const char *name)
{
	const struct Module *module = module_find(name);

	return module != NULL ? module->base : NULL;
}

/**
 * loader_exter() - Give the server on the level the GIC rings on.
 *
 * Return: the GIC's dispatcher, or NULL when none was added.
 */
struct Interrupt *loader_exter(void)
{
	return exterServer;
}

/**
 * loader_held() - Tell how much memory the modules hold: their bases and what they allocated.
 *
 * Return: the bytes.
 */
ULONG loader_held(void)
{
	return heldBytes;
}

/*
 * loader_call: call a server as Exec does (A1 = is_Data, A5 = is_Code, A6 = SysBase), with a
 * number in D0, and tell its answer: 1 when it returns with Z clear.
 */
__asm__(
	"	.text\n"
	"	.even\n"
	"	.globl	_loader_call\n"
	"_loader_call:\n"
	"	movem.l	%%d2-%%d7/%%a2-%%a6,-(%%sp)\n"
	"	movea.l	%c[server](%%sp),%%a0\n"
	"	move.l	%c[number](%%sp),%%d0\n"
	"	movea.l	%c[sysbase](%%sp),%%a6\n"
	"	movea.l	%c[data](%%a0),%%a1\n"
	"	movea.l	%c[code](%%a0),%%a5\n"
	"	jsr	(%%a5)\n"
	"	sne	%%d0\n"
	"	moveq	#1,%%d1\n"
	"	and.l	%%d1,%%d0\n"
	"	movem.l	(%%sp)+,%%d2-%%d7/%%a2-%%a6\n"
	"	rts\n"
	:
	: [server] "i"(48), /* behind the 11 registers saved and the return address */
	  [number] "i"(52),
	  [sysbase] "i"(56),
	  [data] "i"(offsetof(struct Interrupt, is_Data)),
	  [code] "i"(offsetof(struct Interrupt, is_Code)));
