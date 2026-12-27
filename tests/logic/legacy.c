// SPDX-License-Identifier: MPL-2.0
/*
 * legacy.c - a driver that knows gic400.library alone, for LogicInterrupt: it calls through
 * the headers of emu68-gic400-library, as the drivers built before interrupt.library do. Its
 * own file, as those headers and the modules' own name the same things.
 */
#include <stdio.h>
#include <string.h>

#include <exec/interrupts.h>
#include <exec/libraries.h>
#include <libraries/gic400.h>

#define __NOLIBBASE__
#include <proto/gic400.h>

#include <emu68test/logic.h>

#include "model.h"

#define GIC400_CALLS 21u
#define FIRST_CALL_OFFSET 30
#define CALL_OFFSET_STEP 6
#define OPCODE_JMP_ABSOLUTE 0x4EF9u
#define OPCODE_MOVEA_D16_A6_A6 0x2C6Eu /* movea.l d16(a6),a6 */
#define OPCODE_JMP_D16_A6 0x4EEEu	   /* jmp d16(a6) */
#define TARGET_OFFSET 42			   /* of the target's base in the forwarder's: behind the library, the segment list and exec */

/* A forwarder's stub. */
struct Stub
{
	UWORD load;	 /* OPCODE_MOVEA_D16_A6_A6 */
	WORD target; /* TARGET_OFFSET */
	UWORD jump;	 /* OPCODE_JMP_D16_A6 */
	WORD lvo;	 /* the call's own offset */
};

/* A call a test can make: its name and how it is made. */
struct LegacyCall
{
	const char *name;
	LONG (*call)(struct Library *base, ULONG first, ULONG second, struct Interrupt *server, char *detail);
};

/**
 * legacy_stubs_forward() - Check that each of the forwarder's 21 vectors jumps to the same offset of its target.
 * @forwarder: gic400.library's base.
 * @detail: receives what is wrong, LOGIC_VALUE_TEXT characters.
 *
 * Return: TRUE if all do.
 */
BOOL legacy_stubs_forward(const struct Library *forwarder, char *detail)
{
	for (ULONG call = 0; call < GIC400_CALLS; call++)
	{
		LONG lvo = -(FIRST_CALL_OFFSET + (LONG)call * CALL_OFFSET_STEP);
		const UBYTE *vector = (const UBYTE *)forwarder + lvo;
		const struct Stub *stub = *(const struct Stub *const *)(vector + sizeof(UWORD));

		if (*(const UWORD *)vector != OPCODE_JMP_ABSOLUTE || stub->load != OPCODE_MOVEA_D16_A6_A6 ||
			stub->target != TARGET_OFFSET || stub->jump != OPCODE_JMP_D16_A6 || stub->lvo != lvo)
		{
			snprintf(detail, LOGIC_VALUE_TEXT, "the vector at %ld does not forward to %ld", (long)lvo, (long)lvo);
			return FALSE;
		}
	}
	detail[0] = 0;
	return TRUE;
}

/**
 * call_add() - AddIntServerEx().
 * @GIC400_Base: gic400.library.
 * @first: the line.
 * @second: whether it rings on an edge.
 * @server: the server.
 * @detail: unused.
 *
 * Return: the call's result.
 */
static LONG call_add(struct Library *GIC400_Base, ULONG first, ULONG second, struct Interrupt *server, char *detail)
{
	(void)detail;
	return AddIntServerEx(first, 0, (BOOL)second, server);
}

/**
 * call_rem() - RemIntServerEx().
 * @GIC400_Base: gic400.library.
 * @first: the line.
 * @second: unused.
 * @server: the server.
 * @detail: unused.
 *
 * Return: the call's result.
 */
static LONG call_rem(struct Library *GIC400_Base, ULONG first, ULONG second, struct Interrupt *server, char *detail)
{
	(void)second;
	(void)detail;
	return RemIntServerEx(first, server);
}

/**
 * call_status() - GetIntStatus().
 * @GIC400_Base: gic400.library.
 * @first: the line.
 * @second: unused.
 * @server: unused.
 * @detail: receives "pending active enabled", each 0 or 1.
 *
 * Return: the call's result.
 */
static LONG call_status(struct Library *GIC400_Base, ULONG first, ULONG second, struct Interrupt *server, char *detail)
{
	BOOL pending = FALSE;
	BOOL active = FALSE;
	BOOL enabled = FALSE;

	(void)second;
	(void)server;
	LONG result = GetIntStatus(first, &pending, &active, &enabled);
	snprintf(detail, LOGIC_VALUE_TEXT, "%d %d %d", pending != 0, active != 0, enabled != 0);
	return result;
}

/**
 * call_info() - GetControllerInfo().
 * @GIC400_Base: gic400.library.
 * @first: unused.
 * @second: unused.
 * @server: unused.
 * @detail: receives "lines cpus".
 *
 * Return: the call's result.
 */
static LONG call_info(struct Library *GIC400_Base, ULONG first, ULONG second, struct Interrupt *server, char *detail)
{
	struct GICInfo info;

	(void)first;
	(void)second;
	(void)server;
	memset(&info, 0, sizeof(info));
	LONG result = GetControllerInfo(&info);
	snprintf(detail, LOGIC_VALUE_TEXT, "%lu %lu", (unsigned long)info.maxIrqs, (unsigned long)info.cpuCount);
	return result;
}

/* The calls of one line and at most one more number: LONG f(ULONG irq[, UBYTE value]). */
#define SIMPLE_CALL(function, expression)                                                                         \
	static LONG function(struct Library *GIC400_Base, ULONG first, ULONG second, struct Interrupt *server, char *detail) \
	{                                                                                                             \
		(void)first;                                                                                              \
		(void)second;                                                                                             \
		(void)server;                                                                                             \
		(void)detail;                                                                                             \
		return expression;                                                                                        \
	}

SIMPLE_CALL(call_enable, EnableInt(first))
SIMPLE_CALL(call_disable, DisableInt(first))
SIMPLE_CALL(call_set_priority, SetIntPriority(first, (UBYTE)second))
SIMPLE_CALL(call_get_priority, GetIntPriority(first))
SIMPLE_CALL(call_edge, SetIntTriggerEdge(first))
SIMPLE_CALL(call_level, SetIntTriggerLevel(first))
SIMPLE_CALL(call_route, RouteIntToCpu(first, (UBYTE)second))
SIMPLE_CALL(call_unroute, UnrouteIntFromCpu(first, (UBYTE)second))
SIMPLE_CALL(call_query_route, QueryIntRoute(first))
SIMPLE_CALL(call_set_pending, SetIntPending(first))
SIMPLE_CALL(call_clear_pending, ClearIntPending(first))
SIMPLE_CALL(call_set_active, SetIntActive(first))
SIMPLE_CALL(call_clear_active, ClearIntActive(first))
SIMPLE_CALL(call_set_mask, SetPriorityMask((UBYTE)first))
SIMPLE_CALL(call_get_mask, GetPriorityMask())
SIMPLE_CALL(call_running, GetRunningPriority())
SIMPLE_CALL(call_highest, GetHighestPending())

static const struct LegacyCall calls[] = {
	{"AddIntServerEx", call_add},
	{"RemIntServerEx", call_rem},
	{"GetIntStatus", call_status},
	{"EnableInt", call_enable},
	{"DisableInt", call_disable},
	{"SetIntPriority", call_set_priority},
	{"GetIntPriority", call_get_priority},
	{"SetIntTriggerEdge", call_edge},
	{"SetIntTriggerLevel", call_level},
	{"RouteIntToCpu", call_route},
	{"UnrouteIntFromCpu", call_unroute},
	{"QueryIntRoute", call_query_route},
	{"SetIntPending", call_set_pending},
	{"ClearIntPending", call_clear_pending},
	{"SetIntActive", call_set_active},
	{"ClearIntActive", call_clear_active},
	{"SetPriorityMask", call_set_mask},
	{"GetPriorityMask", call_get_mask},
	{"GetRunningPriority", call_running},
	{"GetHighestPending", call_highest},
	{"GetControllerInfo", call_info},
};

_Static_assert(sizeof(calls) / sizeof(calls[0]) == GIC400_CALLS, "every call of gic400.library can be made");

/**
 * legacy_call() - Make one of gic400.library's calls by its name.
 * @base: gic400.library, as a driver opened it.
 * @name: the call.
 * @first: its first number, the line for most.
 * @second: its second number.
 * @server: its server.
 * @detail: receives what the call gave beside its result, LOGIC_VALUE_TEXT characters; "" for most.
 *
 * Return: the call's result; LONG_MIN's place, -0x7FFFFFFF, for a name that is no call.
 */
LONG legacy_call(struct Library *base, const char *name, ULONG first, ULONG second, struct Interrupt *server, char *detail)
{
	detail[0] = 0;
	for (ULONG index = 0; index < LOGIC_COUNT_OF(calls); index++)
	{
		if (strcmp(calls[index].name, name) == 0)
			return calls[index].call(base, first, second, server, detail);
	}
	return -0x7FFFFFFF;
}
