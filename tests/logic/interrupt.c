// SPDX-License-Identifier: MPL-2.0
/*
 * interrupt.c - the logic tier's program (tests/README.md): interrupt.library, gic-400.intc,
 * rp1.intc and the gic400.library forwarder, as they are built, over a device tree and
 * registers of RAM. The program is a driver: it opens libraries, resolves the interrupts of
 * nodes, adds servers and has lines ring.
 *
 *     LogicInterrupt <step>...
 *
 *   Before the modules start
 *     tree=<file>                 the blob to serve
 *     missing=<library>           OpenLibrary() does not find this module
 *     old-gic400                  a gic400.library of version 1 is in exec's list
 *     fail=<count>                the next allocations fail
 *     fail-after=<count>          one allocation fails after this many that succeed
 *     clock=<on|off>              whether the tree names a clock
 *     preset=<rp1>,<line>,<value> an RP1 line's register, as Emu68 left it
 *     routed=<line>,<cpus>        a GIC line's CPUs, as the drivers before a reset left them
 *
 *   A driver's calls
 *     library=<name>              OpenLibrary()
 *     second=<library>            a second copy of a module that runs starts, as from a second resident tag
 *     open=<path>, alias=<name>, find=<compatible>, phandle=<number>
 *                                 choose a node, as emu68-common's devices.py names the devices
 *     resolve=<index>             the node's interrupt: DT_ResolveInterrupt(), then ResolveInterrupt()
 *     specifier=<cell>,...        ResolveInterrupt() with the node as the controller
 *     server=<id>,<priority>,<claims>
 *                                 set up one of the program's servers
 *     add=<number>,<flags>,<id>   AddInterruptServer()
 *     rem=<number>,<id>           RemInterruptServer()
 *     enable=<number>, disable=<number>
 *     get=<number>                GetInterruptAttrsA(), each attribute asked alone
 *     set=<number>,<attribute>,<value>
 *     controllers                 NextInterruptController() to the end
 *
 *   The hardware
 *     time=<us>                   set the clock
 *     ring=<line>,...             the lines ring at the GIC, and Exec calls its dispatcher once
 *     storm=<line>,<count>        the line rings that often, or until the GIC has it disabled
 *     line=<line>                 a GIC line's registers and what the dispatcher calls for it
 *     rp1=<rp1>,<line>            an RP1 line's register, and whether its glue acknowledged
 *     map                         the addresses the modules took from the tree
 *     held                        the memory the modules hold, and whether one has a server on level 6
 *
 *   A controller of the program's own, which collects lines (no hardware)
 *     collector=<lines>,<first>   AddInterruptController() for the chosen node; <first> 0: any number
 *     collector-refuses           its next start of a line fails
 *     uncollect                   RemInterruptController()
 *     mux=<line>                  call what the controller was given for a line
 *     collector-messages=<lines>  before collector=: its first <lines> lines take message interrupts
 *     collector-strays            its next answer to a request for messages names a line it does not have
 *     messages=<count>,<flags>    AllocInterruptMessages() for the chosen node; the program keeps the answer
 *     free=<first>,<count>        FreeInterruptMessages() of that many of the kept answer, from its <first>
 *
 *   A driver built for gic400.library
 *     old=<call>,<first>,<second>,<id>
 *                                 one of its 21 calls, through the forwarder
 *     stubs                       where the forwarder's vectors lead
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define __NOLIBBASE__
#include <proto/devicetree.h>
#include <proto/exec.h>
#include <proto/interrupt.h>
#include <exec/interrupts.h>
#include <exec/libraries.h>
#include <libraries/interrupt.h>

#include <devtree.h>

#include <emu68test/kv.h>
#include <emu68test/logic.h>

#include "model.h"

#define SERVERS 6u
#define COLLECTOR_LINES_MAX 8u
#define MESSAGES_KEPT 16u /* the longest answer of AllocInterruptMessages() the program keeps */
#define CELLS_MAX 4u
#define MESSAGE_ADDRESS_HIGH 0x12u /* where the collector has its messages written: made up, and above 4 GiB */
#define MESSAGE_ADDRESS_LOW 0x4D534930u
#define MESSAGE_DATA_FIRST 0x40u /* the value of its line 0 */
#define STRAY_LINE COLLECTOR_LINES_MAX /* a line it does not have */
#define NUMBERS_MAX 4u
#define NUMBER_BASE_ANY 0
#define UNTOUCHED 0x5A5A5A5Au /* what a variable holds before a question */

/* The GIC's registers, as the model has them */
#define GICD_ISENABLER 0x100u
#define GICD_ISPENDR 0x200u
#define GICD_IPRIORITYR 0x400u
#define GICD_ITARGETSR 0x800u
#define GICD_ICFGR 0xC00u
#define GICC_IAR 0x00Cu
#define GICC_EOIR 0x010u
#define BITS_PER_WORD 32u
#define BITS_PER_BYTE 8u
#define CFG_LINES_PER_WORD 16u
#define CFG_EDGE 2u

/* An RP1's registers */
#define RP1_LINE_REGISTER(line) (0x008u + 4u * (line))
#define RP1_SET 0x800u

/* The program's own recorded calls: what its collecting controller was asked. */
enum ProgramCall
{
	CALL_STARTUP = MODEL_CALL_PROGRAM, /* target the line, value the flags */
	CALL_SHUTDOWN,
	CALL_RETARGET, /* value: 1 when the new target is one of the program's servers */
	CALL_ALLOC,	   /* target the count, value the flags */
	CALL_FREE,	   /* target the line */
};

/* One of the program's servers. */
struct TestServer
{
	struct Interrupt interrupt; /* is_Data points to this structure */
	ULONG calls;				/* how often it ran since the last print */
	ULONG number;				/* D0 at its last call */
	ULONG order;				/* its place among the servers that ran */
	BOOL claims;				/* its answer */
};

/* The program's collecting controller. */
struct Collector
{
	struct InterruptController controller;
	struct Interrupt *targets[COLLECTOR_LINES_MAX]; /* what interrupt.library gave for each line */
	ULONG enabled;									/* a bit a line */
	BOOL registered;
	BOOL refuses; /* the next start of a line fails */
	ULONG messageLines; /* its lines from 0 that take messages */
	ULONG taken;		/* a bit for each of them that is set aside */
	BOOL strays;		/* the next answer names STRAY_LINE */
};

/* The program's state. */
struct Program
{
	struct Library *DeviceTreeBase; /* the served tree, NULL before tree= */
	APTR key;						/* the chosen node */
	struct Library *InterruptBase;	/* NULL before library=interrupt.library */
	struct Library *gic400;			/* NULL before library=gic400.library */
	struct Collector collector;
	struct InterruptMessage messages[MESSAGES_KEPT]; /* the last answer of AllocInterruptMessages() */
};

static struct TestServer servers[SERVERS];
static ULONG served; /* how many servers ran since the last print */

ULONG server_body(struct TestServer *server asm("a1"), ULONG number asm("d0"));
extern void server_entry(void);

/**
 * server_body() - What a server of the program does: note the call, and answer.
 * @server: the server (A1, its is_Data).
 * @number: what the caller passed in D0.
 *
 * Return: non-zero if it claims the interrupt; server_entry makes the Z flag of it.
 */
ULONG server_body(struct TestServer *server asm("a1"), ULONG number asm("d0"))
{
	server->calls++;
	server->number = number;
	server->order = ++served;
	model_served();
	return (ULONG)server->claims;
}

/* server_entry: a server's is_Code. An Exec server answers with the Z flag. */
__asm__("	.text\n"
		"	.even\n"
		"	.globl	_server_entry\n"
		"_server_entry:\n"
		"	jsr	_server_body\n"
		"	tst.l	%d0\n"
		"	rts\n");

/**
 * print_hex() - Print a number in hex under a step's prefix.
 * @prefix: the step's prefix.
 * @name: the fact's name, from its dot.
 * @value: the number.
 */
static void print_hex(const char *prefix, const char *name, ULONG value)
{
	char key[LOGIC_KEY_TEXT];

	logic_key(key, prefix, "%s", name);
	kv_hex(key, value);
}

/**
 * print_result() - Print a call's result under a step's prefix, as .result.
 * @prefix: the step's prefix.
 * @result: an INTERR_ code.
 */
static void print_result(const char *prefix, LONG result)
{
	char key[LOGIC_KEY_TEXT];

	logic_key(key, prefix, ".result");
	kv_num(key, result);
}

/**
 * print_servers() - Print which of the program's servers ran, and forget it.
 * @prefix: the step's prefix.
 *
 * .ran lists them in the order they ran, as <id>:<D0> each.
 */
static void print_servers(const char *prefix)
{
	char text[LOGIC_VALUE_TEXT] = "";
	size_t used = 0;

	for (ULONG place = 1; place <= served; place++)
	{
		for (ULONG id = 0; id < SERVERS; id++)
		{
			if (servers[id].order == place && used < sizeof(text))
				used += (size_t)snprintf(text + used, sizeof(text) - used, "%s%lu:%lu", used != 0 ? " " : "",
										 (unsigned long)id, (unsigned long)servers[id].number);
		}
	}
	logic_print_text(prefix, ".ran", text);
	for (ULONG id = 0; id < SERVERS; id++)
	{
		char name[LOGIC_KEY_TEXT];

		snprintf(name, sizeof(name), ".calls.%lu", (unsigned long)id);
		if (servers[id].calls != 0)
			logic_print_number(prefix, name, servers[id].calls);
		servers[id].calls = 0;
		servers[id].order = 0;
	}
	served = 0;
}

/**
 * some_numbers() - Read up to @max numbers separated by commas, decimal or 0x hex.
 * @text: the text, or NULL.
 * @numbers: where they go.
 * @max: how many there is room for.
 *
 * Return: how many were read; 0 for text that is not such a list.
 */
static ULONG some_numbers(const char *text, ULONG *numbers, ULONG max)
{
	ULONG count = 0;

	while (text != NULL && count < max)
	{
		char *end;

		numbers[count] = strtoul(text, &end, NUMBER_BASE_ANY);
		if (end == text)
			return 0;
		count++;
		if (*end == 0)
			return count;
		if (*end != ',')
			return 0;
		text = end + 1;
	}
	return 0;
}

/**
 * step_tree() - Serve a device tree, with the registers and the clock as before any module.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the blob's file.
 *
 * Return: FALSE without a file that is a tree.
 */
static BOOL step_tree(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;

	(void)prefix;
	program->DeviceTreeBase = operands != NULL ? logic_devicetree_file(operands) : NULL;
	if (program->DeviceTreeBase == NULL)
		return FALSE;
	struct Library *DeviceTreeBase = program->DeviceTreeBase;
	program->key = DT_OpenKey((CONST_STRPTR) "/");
	return TRUE;
}

/**
 * step_missing() - Have OpenLibrary() fail for a module.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the module's name.
 *
 * Return: FALSE without a name.
 */
static BOOL step_missing(void *context, const char *prefix, const char *operands)
{
	(void)context;
	(void)prefix;
	if (operands == NULL)
		return FALSE;
	loader_missing(operands);
	return TRUE;
}

/**
 * step_second() - Start a second copy of a module that runs.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the module's name.
 *
 * Return: FALSE without a name.
 */
static BOOL step_second(void *context, const char *prefix, const char *operands)
{
	(void)context;
	if (operands == NULL)
		return FALSE;
	logic_print_flag(prefix, ".started", loader_second_copy(operands));
	return TRUE;
}

/**
 * step_old_gic400() - Put a gic400.library of version 1 into exec's list.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands.
 */
static BOOL step_old_gic400(void *context, const char *prefix, const char *operands)
{
	(void)context;
	(void)prefix;
	if (operands != NULL)
		return FALSE;
	loader_old_gic400();
	return TRUE;
}

/**
 * step_fail() - Have the next allocations fail.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: how many.
 *
 * Return: FALSE for operands that are not one number.
 */
static BOOL step_fail(void *context, const char *prefix, const char *operands)
{
	ULONG count;

	(void)context;
	(void)prefix;
	if (!logic_numbers(operands, &count, 1))
		return FALSE;
	logic_fail_allocations(count);
	return TRUE;
}

/**
 * step_fail_after() - Have one allocation fail after some that succeed.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: how many succeed.
 *
 * Return: FALSE for operands that are not one number above 0.
 */
static BOOL step_fail_after(void *context, const char *prefix, const char *operands)
{
	ULONG count;

	(void)context;
	(void)prefix;
	if (!logic_numbers(operands, &count, 1) || count == 0)
		return FALSE;
	loader_fail_after(count);
	return TRUE;
}

/**
 * step_clock() - Say whether the tree names a clock.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: on or off.
 *
 * Return: FALSE for neither.
 */
static BOOL step_clock(void *context, const char *prefix, const char *operands)
{
	BOOL on;

	(void)context;
	(void)prefix;
	if (!logic_switch(operands, &on))
		return FALSE;
	model_clock_set(on, 0);
	return TRUE;
}

/**
 * step_time() - Set the clock.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the time in us.
 *
 * Return: FALSE for operands that are not one number.
 */
static BOOL step_time(void *context, const char *prefix, const char *operands)
{
	ULONG now;

	(void)context;
	(void)prefix;
	if (!logic_numbers(operands, &now, 1))
		return FALSE;
	model_clock_set(TRUE, now);
	return TRUE;
}

/**
 * step_preset() - Set an RP1 line's register, as whoever had the line before left it.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the RP1, the line, the value.
 *
 * Return: FALSE for operands that are not these.
 */
static BOOL step_preset(void *context, const char *prefix, const char *operands)
{
	ULONG numbers[3];

	(void)context;
	(void)prefix;
	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] >= MODEL_RP1S)
		return FALSE;
	model_poke(model_rp1[numbers[0]], RP1_LINE_REGISTER(numbers[1]), numbers[2]);
	return TRUE;
}

/**
 * step_routed() - Set a GIC line's CPUs, as a driver before a reset of the 68k left them.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the line, the CPUs.
 *
 * Return: FALSE for operands that are not these.
 */
static BOOL step_routed(void *context, const char *prefix, const char *operands)
{
	ULONG numbers[2];

	(void)context;
	(void)prefix;
	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] >= MODEL_GIC_LINES)
		return FALSE;
	model_gicd[GICD_ITARGETSR + numbers[0]] = (UBYTE)numbers[1];
	return TRUE;
}

/**
 * step_library() - Open a library.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: its name.
 *
 * Return: FALSE without a name.
 */
static BOOL step_library(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;

	if (operands == NULL)
		return FALSE;

	BOOL core = strcmp(operands, INTERRUPTNAME) == 0;
	struct Library *base = loader_open(operands, core ? INTERRUPT_VERSION : 0);

	if (core)
		program->InterruptBase = base;
	if (strcmp(operands, "gic400.library") == 0)
		program->gic400 = base;
	logic_print_flag(prefix, ".opened", base != NULL);
	if (base != NULL)
		logic_print_number(prefix, ".version", base->lib_Version);
	return TRUE;
}

/**
 * step_open() - Choose a node by its path.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the path.
 *
 * Return: FALSE without one.
 */
static BOOL step_open(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *DeviceTreeBase = program->DeviceTreeBase;

	(void)prefix;
	if (operands == NULL || DeviceTreeBase == NULL)
		return FALSE;
	program->key = DT_OpenKey((CONST_STRPTR)operands);
	return TRUE;
}

/**
 * step_alias() - Choose the node an alias names.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the alias.
 *
 * Return: FALSE without one.
 */
static BOOL step_alias(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *DeviceTreeBase = program->DeviceTreeBase;

	(void)prefix;
	if (operands == NULL || DeviceTreeBase == NULL)
		return FALSE;
	CONST_STRPTR path = DT_GetAlias(DeviceTreeBase, (CONST_STRPTR)operands);
	program->key = path != NULL ? DT_OpenKey(path) : NULL;
	return TRUE;
}

/**
 * step_find() - Choose the first node with a name that a driver may take.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the name.
 *
 * Return: FALSE without one.
 */
static BOOL step_find(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;

	(void)prefix;
	if (operands == NULL || program->DeviceTreeBase == NULL)
		return FALSE;
	program->key = DT_FindCompatible(program->DeviceTreeBase, NULL, (CONST_STRPTR)operands, DT_STATUS_OKAY);
	return TRUE;
}

/**
 * step_phandle() - Choose the node with a phandle.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the phandle.
 *
 * Return: FALSE for operands that are not one number.
 */
static BOOL step_phandle(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *DeviceTreeBase = program->DeviceTreeBase;
	ULONG phandle;

	(void)prefix;
	if (!logic_numbers(operands, &phandle, 1) || DeviceTreeBase == NULL)
		return FALSE;
	program->key = DT_FindByPHandle(DeviceTreeBase, DT_OpenKey((CONST_STRPTR) "/"), phandle);
	return TRUE;
}

/**
 * print_route() - Print what ResolveInterrupt() answered.
 * @prefix: the step's prefix.
 * @result: its result.
 * @route: what it filled in.
 */
static void print_route(const char *prefix, LONG result, const struct InterruptRoute *route)
{
	print_result(prefix, result);
	logic_print_number(prefix, ".number", route->ir_Number);
	logic_print_number(prefix, ".flags", route->ir_Flags);
}

/**
 * step_resolve() - Resolve an interrupt of the chosen node, as a driver does.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: which interrupt.
 *
 * Return: FALSE for operands that are not one number, or before the library is open.
 */
static BOOL step_resolve(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *DeviceTreeBase = program->DeviceTreeBase;
	struct Library *InterruptBase = program->InterruptBase;
	struct dt_interrupt interrupt = {0};
	struct InterruptRoute route = {UNTOUCHED, UNTOUCHED};
	ULONG index;

	if (!logic_numbers(operands, &index, 1) || InterruptBase == NULL)
		return FALSE;

	BOOL found = DT_ResolveInterrupt(DeviceTreeBase, program->key, index, &interrupt);
	logic_print_flag(prefix, ".found", found);
	if (!found)
		return TRUE;
	logic_print_text(prefix, ".controller", (const char *)DT_GetKeyName(interrupt.controller));
	print_route(prefix, ResolveInterrupt(interrupt.controller, (CONST ULONG *)interrupt.specifier, interrupt.cells, &route),
				&route);
	return TRUE;
}

/**
 * step_specifier() - Resolve a specifier at the chosen node.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the cells.
 *
 * Return: FALSE for operands that are not numbers, or before the library is open.
 */
static BOOL step_specifier(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	struct InterruptRoute route = {UNTOUCHED, UNTOUCHED};
	ULONG cells[CELLS_MAX];
	ULONG count = some_numbers(operands, cells, CELLS_MAX);

	if (count == 0 || InterruptBase == NULL)
		return FALSE;
	print_route(prefix, ResolveInterrupt(program->key, cells, count, &route), &route);
	return TRUE;
}

/**
 * step_server() - Set up one of the program's servers.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: its id, its priority, whether it claims.
 *
 * Return: FALSE for operands that are not these.
 */
static BOOL step_server(void *context, const char *prefix, const char *operands)
{
	ULONG numbers[3];

	(void)context;
	(void)prefix;
	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] >= SERVERS)
		return FALSE;
	servers[numbers[0]].interrupt.is_Node.ln_Pri = (BYTE)numbers[1];
	servers[numbers[0]].claims = numbers[2] != 0;
	return TRUE;
}

/**
 * step_add() - AddInterruptServer().
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the number, the flags, the server's id.
 *
 * Return: FALSE for operands that are not these, or before the library is open.
 */
static BOOL step_add(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	ULONG numbers[3];

	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[2] >= SERVERS || InterruptBase == NULL)
		return FALSE;
	print_result(prefix, AddInterruptServer(numbers[0], numbers[1], &servers[numbers[2]].interrupt));
	return TRUE;
}

/**
 * step_rem() - RemInterruptServer().
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the number, the server's id.
 *
 * Return: FALSE for operands that are not these, or before the library is open.
 */
static BOOL step_rem(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	ULONG numbers[2];

	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[1] >= SERVERS || InterruptBase == NULL)
		return FALSE;
	print_result(prefix, RemInterruptServer(numbers[0], &servers[numbers[1]].interrupt));
	return TRUE;
}

/**
 * step_enable() - EnableInterrupt().
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the number.
 *
 * Return: FALSE for operands that are not one number, or before the library is open.
 */
static BOOL step_enable(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	ULONG number;

	if (!logic_numbers(operands, &number, 1) || InterruptBase == NULL)
		return FALSE;
	print_result(prefix, EnableInterrupt(number));
	return TRUE;
}

/**
 * step_disable() - DisableInterrupt().
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the number.
 *
 * Return: FALSE for operands that are not one number, or before the library is open.
 */
static BOOL step_disable(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	ULONG number;

	if (!logic_numbers(operands, &number, 1) || InterruptBase == NULL)
		return FALSE;
	print_result(prefix, DisableInterrupt(number));
	return TRUE;
}

/* The attributes by the names the steps use. */
static const struct
{
	const char *name; /* in get='s output and set='s operands */
	ULONG tag;
} attributes[] = {
	{"line", INTA_Line},		 {"servers", INTA_Servers},	  {"flags", INTA_Flags},	   {"enabled", INTA_Enabled},
	{"pending", INTA_Pending},	 {"active", INTA_Active},	  {"priority", INTA_Priority}, {"cpus", INTA_CPUs},
	{"unclaimed", INTA_Unclaimed}, {"stormed", INTA_Stormed},
};

/**
 * step_get() - Ask for every attribute of a line, each alone.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the number.
 *
 * An attribute the line does not have is not printed. .controller is the name of its controller.
 *
 * Return: FALSE for operands that are not one number, or before the library is open.
 */
static BOOL step_get(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	struct InterruptController *controller = NULL;
	ULONG number;

	if (!logic_numbers(operands, &number, 1) || InterruptBase == NULL)
		return FALSE;
	if (GetInterruptAttrs(number, INTA_Controller, (ULONG)&controller, TAG_DONE) == 1 && controller != NULL)
		logic_print_text(prefix, ".controller", controller->ic_Node.ln_Name);
	for (ULONG index = 0; index < LOGIC_COUNT_OF(attributes); index++)
	{
		char name[LOGIC_KEY_TEXT];
		ULONG value = UNTOUCHED;

		snprintf(name, sizeof(name), ".%s", attributes[index].name);
		if (GetInterruptAttrs(number, attributes[index].tag, (ULONG)&value, TAG_DONE) == 1)
			logic_print_number(prefix, name, value);
	}
	return TRUE;
}

/**
 * step_set() - Set one attribute of a line.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the number, the attribute's name, the value.
 *
 * Return: FALSE for operands that are not these, or before the library is open.
 */
static BOOL step_set(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	char name[LOGIC_KEY_TEXT];
	unsigned long number;
	unsigned long value;

	if (operands == NULL || InterruptBase == NULL || sscanf(operands, "%lu,%31[a-z],%lu", &number, name, &value) != 3)
		return FALSE;
	for (ULONG index = 0; index < LOGIC_COUNT_OF(attributes); index++)
	{
		if (strcmp(attributes[index].name, name) == 0)
		{
			logic_print_number(prefix, ".changed", SetInterruptAttrs(number, attributes[index].tag, value, TAG_DONE));
			return TRUE;
		}
	}
	return FALSE;
}

/**
 * step_controllers() - List the controllers.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands, or before the library is open.
 */
static BOOL step_controllers(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *DeviceTreeBase = program->DeviceTreeBase;
	struct Library *InterruptBase = program->InterruptBase;
	struct InterruptController *controller = NULL;
	ULONG count = 0;

	if (operands != NULL || InterruptBase == NULL)
		return FALSE;
	while ((controller = NextInterruptController(controller)) != NULL)
	{
		char name[LOGIC_KEY_TEXT];
		char text[LOGIC_VALUE_TEXT];

		snprintf(name, sizeof(name), ".controller.%lu", (unsigned long)count++);
		snprintf(text, sizeof(text), "%s|%s|%lu|%lu", controller->ic_Node.ln_Name,
				 (const char *)DT_GetKeyName(controller->ic_Key), (unsigned long)controller->ic_FirstNumber,
				 (unsigned long)controller->ic_Lines);
		logic_print_text(prefix, name, text);
	}
	logic_print_number(prefix, ".controllers", count);
	return TRUE;
}

/**
 * gic_bit() - Read a line's bit in one of the distributor's banks.
 * @bank: the bank.
 * @line: the line.
 *
 * Return: the bit.
 */
static BOOL gic_bit(ULONG bank, ULONG line)
{
	return (model_read(model_gicd, bank + line / BITS_PER_WORD * sizeof(ULONG)) >> (line % BITS_PER_WORD) & 1) != 0;
}

/**
 * step_ring() - Have lines ring at the GIC, and call its dispatcher once, as Exec does.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the lines, in the order the GIC presents them.
 *
 * Return: FALSE for operands that are not lines, or before the GIC's driver hooked in.
 */
static BOOL step_ring(void *context, const char *prefix, const char *operands)
{
	ULONG lines[MODEL_QUEUE];
	ULONG count = some_numbers(operands, lines, MODEL_QUEUE);

	(void)context;
	if (count == 0 || loader_exter() == NULL)
		return FALSE;
	model_ring(lines, count);
	logic_print_flag(prefix, ".claimed", loader_call(loader_exter(), 0, logic_exec()) != 0);
	logic_print_number(prefix, ".ended", model_read(model_gicc, GICC_EOIR));
	logic_print_number(prefix, ".left", model_read(model_gicc, GICC_IAR));
	print_servers(prefix);
	return TRUE;
}

/**
 * step_none() - Call the GIC's dispatcher while no line rings.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands, or before the GIC's driver hooked in.
 */
static BOOL step_none(void *context, const char *prefix, const char *operands)
{
	(void)context;
	if (operands != NULL || loader_exter() == NULL)
		return FALSE;
	model_poke(model_gicc, GICC_IAR, MODEL_NO_LINE);
	logic_print_flag(prefix, ".claimed", loader_call(loader_exter(), 0, logic_exec()) != 0);
	return TRUE;
}

/**
 * step_storm() - Have a line ring again and again, until the GIC has it disabled.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the line, and how often at most.
 *
 * Return: FALSE for operands that are not these, or before the GIC's driver hooked in.
 */
static BOOL step_storm(void *context, const char *prefix, const char *operands)
{
	ULONG numbers[2];
	ULONG rings = 0;

	(void)context;
	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || loader_exter() == NULL)
		return FALSE;
	while (rings < numbers[1] && gic_bit(GICD_ISENABLER, numbers[0]))
	{
		model_ring(&numbers[0], 1);
		loader_call(loader_exter(), 0, logic_exec());
		rings++;
	}
	logic_print_number(prefix, ".rings", rings);
	print_servers(prefix);
	return TRUE;
}

/**
 * target_name() - Say what a target is.
 * @program: the program's state.
 * @target: what a controller calls for a line.
 * @name: receives "none", "server<id>", "glue" (an RP1's, for a level line) or "runner"
 *        (interrupt.library's, for a line with several servers).
 */
static void target_name(const struct Program *program, const struct Interrupt *target, char *name)
{
	struct Library *InterruptBase = program->InterruptBase;
	struct InterruptController *controller = NULL;

	strcpy(name, target != NULL ? "runner" : "none");
	for (ULONG id = 0; id < SERVERS; id++)
	{
		if (target == &servers[id].interrupt)
			snprintf(name, LOGIC_VALUE_TEXT, "server%lu", (unsigned long)id);
	}
	while (InterruptBase != NULL && target != NULL && (controller = NextInterruptController(controller)) != NULL)
	{
		if (strcmp(controller->ic_Node.ln_Name, "RP1") == 0 && peek_rp1_glue(controller, target))
			strcpy(name, "glue");
	}
}

/**
 * step_line() - Print a GIC line's registers, and what the dispatcher calls for it.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the line.
 *
 * Return: FALSE for operands that are not one line.
 */
static BOOL step_line(void *context, const char *prefix, const char *operands)
{
	char name[LOGIC_VALUE_TEXT];
	ULONG line;

	if (!logic_numbers(operands, &line, 1) || line >= MODEL_GIC_LINES)
		return FALSE;

	ULONG config = model_read(model_gicd, GICD_ICFGR + line / CFG_LINES_PER_WORD * sizeof(ULONG));

	logic_print_flag(prefix, ".enabled", gic_bit(GICD_ISENABLER, line));
	logic_print_flag(prefix, ".pending", gic_bit(GICD_ISPENDR, line));
	logic_print_flag(prefix, ".edge", (config >> (line % CFG_LINES_PER_WORD * 2) & CFG_EDGE) != 0);
	logic_print_number(prefix, ".priority", model_gicd[GICD_IPRIORITYR + line]);
	logic_print_number(prefix, ".cpus", model_gicd[GICD_ITARGETSR + line]);
	logic_print_number(prefix, ".guard", peek_gic_guard(line));
	target_name(context, peek_gic_target(line), name);
	logic_print_text(prefix, ".target", name);
	return TRUE;
}

/**
 * step_rp1() - Print an RP1 line's register, and whether its glue acknowledged since the last look.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the RP1, the line.
 *
 * The glue writes the "set" copy itself, where the model's own writes leave nothing.
 *
 * Return: FALSE for operands that are not these.
 */
static BOOL step_rp1(void *context, const char *prefix, const char *operands)
{
	ULONG numbers[2];

	(void)context;
	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] >= MODEL_RP1S)
		return FALSE;

	UBYTE *page = model_rp1[numbers[0]];
	ULONG reg = RP1_LINE_REGISTER(numbers[1]);

	print_hex(prefix, ".register", model_read(page, reg));
	print_hex(prefix, ".glue_wrote", model_read(page, RP1_SET + reg));
	model_poke(page, RP1_SET + reg, 0);
	return TRUE;
}

/**
 * step_mip() - Print the registers a MIP block was set up with.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the block, in the order the module asked for their registers.
 *
 * Return: FALSE for an operand that is not one of the model's blocks.
 */
static BOOL step_mip(void *context, const char *prefix, const char *operands)
{
	static const struct
	{
		const char *name;
		ULONG offset;
	} registers[] = {
		{".edge_low", 0x20},	  {".edge_high", 0x30},		{".host_mask_low", 0x40},
		{".host_mask_high", 0x50}, {".vpu_mask_low", 0x60}, {".vpu_mask_high", 0x70},
	};
	ULONG mip;

	(void)context;
	if (!logic_numbers(operands, &mip, 1) || mip >= MODEL_MIPS)
		return FALSE;
	for (ULONG index = 0; index < LOGIC_COUNT_OF(registers); index++)
		print_hex(prefix, registers[index].name, model_read(model_mip[mip], registers[index].offset));
	return TRUE;
}

/**
 * step_map() - Print the addresses the modules took from the tree.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands.
 */
static BOOL step_map(void *context, const char *prefix, const char *operands)
{
	(void)context;
	if (operands != NULL)
		return FALSE;
	print_hex(prefix, ".distributor", model_gic_address(0));
	print_hex(prefix, ".cpu_interface", model_gic_address(1));
	logic_print_number(prefix, ".rp1s", model_rp1_count());
	for (ULONG rp1 = 0; rp1 < model_rp1_count(); rp1++)
	{
		char name[LOGIC_KEY_TEXT];

		snprintf(name, sizeof(name), ".rp1.%lu", (unsigned long)rp1);
		print_hex(prefix, name, model_rp1_address(rp1));
	}
	logic_print_number(prefix, ".mips", model_mip_count());
	for (ULONG mip = 0; mip < model_mip_count(); mip++)
	{
		char name[LOGIC_KEY_TEXT];

		snprintf(name, sizeof(name), ".mip.%lu", (unsigned long)mip);
		print_hex(prefix, name, model_mip_address(mip));
	}
	return TRUE;
}

/**
 * step_held() - Print what the modules hold of the system: memory, and a server on the level the GIC rings on.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands.
 */
static BOOL step_held(void *context, const char *prefix, const char *operands)
{
	(void)context;
	if (operands != NULL)
		return FALSE;
	logic_print_number(prefix, ".bytes", loader_held());
	logic_print_flag(prefix, ".level6", loader_exter() != NULL);
	return TRUE;
}

/**
 * collector_decode() - The collector's specifier: <line>.
 * @controller: the collector (A0).
 * @specifier: the cell (A1).
 * @cells: how many there are (D0).
 * @route: receives the line (A2).
 *
 * Return: INTERR_OK, or INTERR_DEVTREE for another length.
 */
static LONG collector_decode(struct InterruptController *controller asm("a0"), CONST ULONG *specifier asm("a1"),
							 ULONG cells asm("d0"), struct InterruptRoute *route asm("a2"))
{
	(void)controller;
	if (cells != 1)
		return INTERR_DEVTREE;
	route->ir_Number = specifier[0];
	route->ir_Flags = 0;
	return INTERR_OK;
}

/**
 * collector_startup() - Take a line's target.
 * @controller: the collector (A0).
 * @line: the line (D0).
 * @flags: its flags (D1).
 * @target: what to call (A1).
 *
 * Return: INTERR_OK, or INTERR_UNSUPPORTED once after collector-refuses.
 */
static LONG collector_startup(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
							  struct Interrupt *target asm("a1"))
{
	struct Collector *collector = controller->ic_Data;

	logic_record(CALL_STARTUP, (APTR)line, flags);
	if (collector->refuses)
	{
		collector->refuses = FALSE;
		return INTERR_UNSUPPORTED;
	}
	collector->targets[line] = target;
	collector->enabled |= 1UL << line;
	return INTERR_OK;
}

/**
 * collector_shutdown() - Give a line's target back.
 * @controller: the collector (A0).
 * @line: the line (D0).
 */
static void collector_shutdown(struct InterruptController *controller asm("a0"), ULONG line asm("d0"))
{
	struct Collector *collector = controller->ic_Data;

	logic_record(CALL_SHUTDOWN, (APTR)line, 0);
	collector->targets[line] = NULL;
	collector->enabled &= ~(1UL << line);
}

/**
 * collector_retarget() - Take another target for a line.
 * @controller: the collector (A0).
 * @line: the line (D0).
 * @flags: its flags (D1).
 * @target: what to call from now on (A1).
 */
static void collector_retarget(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
							   struct Interrupt *target asm("a1"))
{
	struct Collector *collector = controller->ic_Data;
	BOOL own = FALSE;

	(void)flags;
	for (ULONG id = 0; id < SERVERS; id++)
		own = own || target == &servers[id].interrupt;
	logic_record(CALL_RETARGET, (APTR)line, (ULONG)own);
	collector->targets[line] = target;
}

/**
 * collector_get_attr() - The collector's one attribute: whether a line is enabled.
 * @controller: the collector (A0).
 * @line: the line (D0).
 * @tag: the attribute (D1).
 * @value: receives it (A1).
 *
 * Return: FALSE for any other.
 */
static BOOL collector_get_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
							   ULONG *value asm("a1"))
{
	const struct Collector *collector = controller->ic_Data;

	if (tag != INTA_Enabled)
		return FALSE;
	*value = collector->enabled >> line & 1;
	return TRUE;
}

/**
 * collector_set_attr() - Enable or disable a line.
 * @controller: the collector (A0).
 * @line: the line (D0).
 * @tag: the attribute (D1).
 * @value: its value (D2).
 *
 * Return: FALSE for any other attribute.
 */
static BOOL collector_set_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
							   ULONG value asm("d2"))
{
	struct Collector *collector = controller->ic_Data;

	if (tag != INTA_Enabled)
		return FALSE;
	collector->enabled = value != 0 ? collector->enabled | 1UL << line : collector->enabled & ~(1UL << line);
	return TRUE;
}

static const struct InterruptControllerOps collectorOps = {
	collector_decode, collector_startup, collector_shutdown, collector_retarget, collector_get_attr, collector_set_attr,
	NULL,			  NULL, /* no message interrupts */
};

/**
 * collector_free_run() - Find free message lines of the collector.
 * @collector: the collector.
 * @count: how many.
 * @block: TRUE for lines that follow each other from a multiple of @count.
 *
 * Return: a bit for each line found; 0 if there are not that many.
 */
static ULONG collector_free_run(const struct Collector *collector, ULONG count, BOOL block)
{
	ULONG found = 0;
	ULONG have = 0;

	for (ULONG line = 0; line < collector->messageLines && have < count; line++)
	{
		if (block && line % count == 0)
		{
			found = 0;
			have = 0;
		}
		if ((collector->taken & 1UL << line) == 0)
		{
			found |= 1UL << line;
			have++;
		}
		else if (block)
			line |= count - 1; /* this block has a taken line: on to the next */
	}
	return have == count ? found : 0;
}

/**
 * collector_alloc_messages() - Set message lines aside.
 * @controller: the collector (A0).
 * @count: how many (D0).
 * @flags: INTMF_ flags (D1).
 * @messages: receives them (A1).
 *
 * Return: INTERR_OK, or INTERR_NO_MESSAGES.
 */
static LONG collector_alloc_messages(struct InterruptController *controller asm("a0"), ULONG count asm("d0"),
									 ULONG flags asm("d1"), struct InterruptMessage *messages asm("a1"))
{
	struct Collector *collector = controller->ic_Data;
	ULONG found = collector_free_run(collector, count, (flags & INTMF_BLOCK) != 0);
	ULONG index = 0;

	logic_record(CALL_ALLOC, (APTR)count, flags);
	if (found == 0)
		return INTERR_NO_MESSAGES;
	collector->taken |= found;
	for (ULONG line = 0; line < collector->messageLines; line++)
	{
		if ((found & 1UL << line) == 0)
			continue;
		messages[index].im_Number = line;
		messages[index].im_Flags = INTF_EDGE;
		messages[index].im_AddressHigh = MESSAGE_ADDRESS_HIGH;
		messages[index].im_AddressLow = MESSAGE_ADDRESS_LOW;
		messages[index].im_Data = MESSAGE_DATA_FIRST + line;
		index++;
	}
	if (collector->strays)
	{
		collector->strays = FALSE;
		collector->taken &= ~(1UL << messages[count - 1].im_Number);
		messages[count - 1].im_Number = STRAY_LINE;
	}
	return INTERR_OK;
}

/**
 * collector_free_message() - Take a message line back.
 * @controller: the collector (A0).
 * @line: the line (D0).
 */
static void collector_free_message(struct InterruptController *controller asm("a0"), ULONG line asm("d0"))
{
	struct Collector *collector = controller->ic_Data;

	logic_record(CALL_FREE, (APTR)line, 0);
	collector->taken &= ~(1UL << line);
}

static const struct InterruptControllerOps collectorMessageOps = {
	collector_decode,	collector_startup,	collector_shutdown,		  collector_retarget,
	collector_get_attr, collector_set_attr, collector_alloc_messages, collector_free_message,
};

/**
 * step_collector() - Register the program's controller for the chosen node.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: how many lines, and the number of the first; 0 lets the library choose.
 *
 * Return: FALSE for operands that are not these, or before the library is open.
 */
static BOOL step_collector(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	struct Collector *collector = &program->collector;
	ULONG numbers[2];

	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] > COLLECTOR_LINES_MAX || InterruptBase == NULL)
		return FALSE;
	collector->controller.ic_Node.ln_Name = (char *)"collector";
	collector->controller.ic_Key = program->key;
	collector->controller.ic_Lines = numbers[0];
	collector->controller.ic_FirstNumber = numbers[1] != 0 ? numbers[1] : INTC_ANY_NUMBER;
	collector->controller.ic_Ops = collector->messageLines != 0 ? &collectorMessageOps : &collectorOps;
	collector->controller.ic_Data = collector;

	LONG result = AddInterruptController(&collector->controller);

	collector->registered = collector->registered || result == INTERR_OK;
	print_result(prefix, result);
	logic_print_number(prefix, ".first", collector->controller.ic_FirstNumber);
	return TRUE;
}

/**
 * step_collector_refuses() - Have the collector's next start of a line fail.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands.
 */
static BOOL step_collector_refuses(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;

	(void)prefix;
	if (operands != NULL)
		return FALSE;
	program->collector.refuses = TRUE;
	return TRUE;
}

/**
 * step_collector_messages() - Have the collector's first lines take message interrupts.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: how many of its lines.
 *
 * Return: FALSE for operands that are not a number of lines it can have.
 */
static BOOL step_collector_messages(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	ULONG lines;

	(void)prefix;
	if (!logic_numbers(operands, &lines, 1) || lines > COLLECTOR_LINES_MAX)
		return FALSE;
	program->collector.messageLines = lines;
	return TRUE;
}

/**
 * step_collector_strays() - Have the collector's next answer name a line it does not have.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands.
 */
static BOOL step_collector_strays(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;

	(void)prefix;
	if (operands != NULL)
		return FALSE;
	program->collector.strays = TRUE;
	return TRUE;
}

/**
 * step_messages() - Ask the chosen node's controller for message interrupts.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: how many, and the INTMF_ flags.
 *
 * Return: FALSE for operands that are not these, for more than the program keeps, or before the
 * library is open.
 */
static BOOL step_messages(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	ULONG numbers[2];

	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] > MESSAGES_KEPT ||
		InterruptBase == NULL)
		return FALSE;

	LONG result = AllocInterruptMessages(program->key, numbers[0], numbers[1], program->messages);

	print_result(prefix, result);
	for (ULONG index = 0; result == INTERR_OK && index < numbers[0]; index++)
	{
		const struct InterruptMessage *message = &program->messages[index];
		char name[LOGIC_VALUE_TEXT];
		char text[LOGIC_VALUE_TEXT];

		snprintf(name, sizeof(name), ".message.%lu", (unsigned long)index);
		snprintf(text, sizeof(text), "%lu|%lu|0x%lx%08lx|0x%lx", (unsigned long)message->im_Number,
				 (unsigned long)message->im_Flags, (unsigned long)message->im_AddressHigh,
				 (unsigned long)message->im_AddressLow, (unsigned long)message->im_Data);
		logic_print_text(prefix, name, text);
	}
	return TRUE;
}

/**
 * step_free() - Give message interrupts of the kept answer back.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the first of the kept answer, and how many.
 *
 * Return: FALSE for operands that are not these or pass the kept answer, or before the library
 * is open.
 */
static BOOL step_free(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;
	ULONG numbers[2];

	if (!logic_numbers(operands, numbers, LOGIC_COUNT_OF(numbers)) || numbers[0] >= MESSAGES_KEPT ||
		numbers[1] > MESSAGES_KEPT - numbers[0] || InterruptBase == NULL)
		return FALSE;
	print_result(prefix, FreeInterruptMessages(&program->messages[numbers[0]], numbers[1]));
	return TRUE;
}

/**
 * step_uncollect() - Take the program's controller out of the library.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands, or before the library is open.
 */
static BOOL step_uncollect(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	struct Library *InterruptBase = program->InterruptBase;

	if (operands != NULL || InterruptBase == NULL)
		return FALSE;
	print_result(prefix, RemInterruptController(&program->collector.controller));
	return TRUE;
}

/**
 * step_mux() - Call what the collector was given for a line, as its own server would.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the line.
 *
 * Return: FALSE for operands that are not one of its lines.
 */
static BOOL step_mux(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	ULONG line;

	if (!logic_numbers(operands, &line, 1) || line >= COLLECTOR_LINES_MAX)
		return FALSE;

	struct Interrupt *target = program->collector.targets[line];

	logic_print_flag(prefix, ".target", target != NULL);
	if (target != NULL)
		logic_print_flag(prefix, ".claimed", loader_call(target, UNTOUCHED, logic_exec()) != 0);
	print_servers(prefix);
	return TRUE;
}

/**
 * step_old() - Make one of gic400.library's calls, as a driver built for it does.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: the call's name, its two numbers, a server's id.
 *
 * Return: FALSE for operands that are not these, or before gic400.library is open.
 */
static BOOL step_old(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	char name[LOGIC_KEY_TEXT];
	char detail[LOGIC_VALUE_TEXT];
	unsigned long numbers[3];

	if (operands == NULL || program->gic400 == NULL ||
		sscanf(operands, "%31[A-Za-z],%li,%li,%lu", name, (long *)&numbers[0], (long *)&numbers[1], &numbers[2]) != 4 ||
		numbers[2] >= SERVERS)
		return FALSE;
	print_result(prefix, legacy_call(program->gic400, name, numbers[0], numbers[1], &servers[numbers[2]].interrupt, detail));
	logic_print_text(prefix, ".detail", detail);
	return TRUE;
}

/**
 * step_stubs() - Check where the forwarder's vectors lead.
 * @context: the program's state.
 * @prefix: the step's prefix.
 * @operands: none.
 *
 * Return: FALSE for operands, or before gic400.library is open.
 */
static BOOL step_stubs(void *context, const char *prefix, const char *operands)
{
	struct Program *program = context;
	char detail[LOGIC_VALUE_TEXT];

	if (operands != NULL || program->gic400 == NULL)
		return FALSE;
	logic_print_flag(prefix, ".forward", legacy_stubs_forward(program->gic400, detail));
	logic_print_text(prefix, ".detail", detail);
	return TRUE;
}

/**
 * call_name() - Name a recorded call of the model or of the collector.
 * @call: the call.
 * @value: receives "<rp1>.<line> <bits>" or "<line> <value>".
 *
 * Return: the kind's name, or NULL for a kind that is neither's.
 */
static const char *call_name(const struct LogicCall *call, char *value)
{
	static const char *const names[] = {"set", "clear", "whole", "startup", "shutdown", "retarget", "alloc", "free"};
	ULONG target = (ULONG)call->target;

	if (call->kind < MODEL_RP1_SET || call->kind > CALL_FREE)
		return NULL;
	if (call->kind < MODEL_CALL_PROGRAM)
		snprintf(value, LOGIC_VALUE_TEXT, "%lu.%lu 0x%lx", (unsigned long)(target >> 8), (unsigned long)(target & 0xFF),
				 (unsigned long)call->value);
	else
		snprintf(value, LOGIC_VALUE_TEXT, "%lu %lu", (unsigned long)target, (unsigned long)call->value);
	return names[call->kind - MODEL_RP1_SET];
}

/**
 * print_state() - After each step: the writes to the RP1s and the collector's calls, whether
 * Forbid(), Disable() and the semaphores are left balanced, and how often the step called Disable().
 * @context: the program's state.
 * @prefix: the step's prefix.
 */
static void print_state(const void *context, const char *prefix)
{
	(void)context;
	logic_print_calls(prefix, call_name);
	logic_print_flag(prefix, ".balanced", logic_forbids() == 0 && logic_semaphores() == 0);
	logic_print_number(prefix, ".disables", loader_disables());
}

static const struct LogicStep steps[] = {
	{"tree", step_tree},
	{"missing", step_missing},
	{"old-gic400", step_old_gic400},
	{"second", step_second},
	{"fail", step_fail},
	{"fail-after", step_fail_after},
	{"clock", step_clock},
	{"time", step_time},
	{"preset", step_preset},
	{"routed", step_routed},
	{"library", step_library},
	{"open", step_open},
	{"alias", step_alias},
	{"find", step_find},
	{"phandle", step_phandle},
	{"resolve", step_resolve},
	{"specifier", step_specifier},
	{"server", step_server},
	{"add", step_add},
	{"rem", step_rem},
	{"enable", step_enable},
	{"disable", step_disable},
	{"get", step_get},
	{"set", step_set},
	{"controllers", step_controllers},
	{"ring", step_ring},
	{"none", step_none},
	{"storm", step_storm},
	{"line", step_line},
	{"rp1", step_rp1},
	{"mip", step_mip},
	{"map", step_map},
	{"held", step_held},
	{"collector", step_collector},
	{"collector-refuses", step_collector_refuses},
	{"uncollect", step_uncollect},
	{"collector-messages", step_collector_messages},
	{"collector-strays", step_collector_strays},
	{"messages", step_messages},
	{"free", step_free},
	{"mux", step_mux},
	{"old", step_old},
	{"stubs", step_stubs},
};

static const struct LogicProgram logicProgram = {"LogicInterrupt", steps, LOGIC_COUNT_OF(steps), print_state};

/**
 * main() - Make the steps given.
 * @argc: the argument count.
 * @argv: the steps.
 *
 * Return: logic_main()'s.
 */
int main(int argc, char **argv)
{
	static struct Program program;

	for (ULONG id = 0; id < SERVERS; id++)
	{
		servers[id].interrupt.is_Node.ln_Type = NT_INTERRUPT;
		servers[id].interrupt.is_Node.ln_Name = (char *)"LogicInterrupt";
		servers[id].interrupt.is_Data = &servers[id];
		servers[id].interrupt.is_Code = server_entry;
		servers[id].claims = TRUE;
	}
	model_reset();
	model_clock_set(TRUE, 0);
	loader_install();
	return logic_main(&logicProgram, &program, argc, argv);
}
