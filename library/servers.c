// SPDX-License-Identifier: MPL-2.0
/*
 * servers.c - the servers of a line.
 *
 * With one server the controller calls that server itself. With more, it calls the line's
 * runner (chain.c), which calls each. The controller is told whenever what it has to call
 * changes.
 *
 * A server's struct Interrupt is never linked into a list here: the line keeps a record of its
 * own for each. So a driver may give one struct Interrupt to several lines, as gic400.library
 * allowed, and a controller may hand a driver's server on to the controller above it.
 */
#include <exec/memory.h>

#include "interrupt_private.h"

#include <debug.h>
#include <minlist.h>

/**
 * line_find_server() - Find a server's record on a line.
 * @line: the line.
 * @server: the server.
 *
 * Return: the record, or NULL if the server is not on the line.
 */
static struct InterruptServer *line_find_server(const struct InterruptLine *line, const struct Interrupt *server)
{
	for (struct MinNode *node = line->servers.mlh_Head; node->mln_Succ != NULL; node = node->mln_Succ)
	{
		struct InterruptServer *record = (struct InterruptServer *)node;

		if (record->server == server)
			return record;
	}
	return NULL;
}

/**
 * server_alloc() - Make the record of a server.
 * @SysBase: exec.library.
 * @server: the server.
 *
 * Return: the record, not linked yet, or NULL without memory.
 */
static struct InterruptServer *server_alloc(struct ExecBase *SysBase, struct Interrupt *server)
{
	struct InterruptServer *record = alloc_record(SysBase, sizeof(*record));

	if (record != NULL)
	{
		record->server = server;
		record->node.ln_Pri = server->is_Node.ln_Pri;
	}
	return record;
}

/**
 * line_insert_server() - Put a record into a line's list: behind those of its priority and above.
 * @SysBase: exec.library.
 * @line: the line.
 * @record: the record.
 *
 * With interrupts off, as the runner reads the list in one.
 */
static void line_insert_server(struct ExecBase *SysBase, struct InterruptLine *line, struct InterruptServer *record)
{
	Disable();
	Enqueue((struct List *)&line->servers, &record->node);
	line->count++;
	Enable();
}

/**
 * line_add_first_server() - Give a line its first server.
 * @base: library base, its semaphore held.
 * @controller: the line's controller.
 * @index: the line at the controller.
 * @flags: the server's INTF_ flags.
 * @server: the server.
 *
 * Return: INTERR_OK, INTERR_NO_MEMORY, or the error of the controller's Startup.
 */
static LONG line_add_first_server(struct InterruptBase *base, struct InterruptController *controller, ULONG index,
								  ULONG flags, struct Interrupt *server)
{
	struct ExecBase *SysBase = base->sysBase;
	struct InterruptLine *line = alloc_record(SysBase, sizeof(*line));
	struct InterruptServer *record = line != NULL ? server_alloc(SysBase, server) : NULL;

	if (record == NULL)
	{
		if (line != NULL)
			free_record(SysBase, line, sizeof(*line));
		return INTERR_NO_MEMORY;
	}

	line->runner.is_Node.ln_Type = NT_INTERRUPT;
	line->runner.is_Node.ln_Name = controller->ic_Node.ln_Name;
	line->runner.is_Data = line;
	line->runner.is_Code = (void (*)(void))chain_run;
	_NewMinList(&line->servers);
	line->sysBase = SysBase;
	line->number = controller->ic_FirstNumber + index;
	line->flags = flags;
	line_insert_server(SysBase, line, record);

	Disable();
	controller_lines(controller)[index] = line;
	Enable();

	LONG result = controller->ic_Ops->ico_Startup(controller, index, flags, server);
	if (result != INTERR_OK)
	{
		Disable();
		controller_lines(controller)[index] = NULL;
		Enable();
		free_record(SysBase, record, sizeof(*record));
		free_record(SysBase, line, sizeof(*line));
	}
	return result;
}

/**
 * line_add_server() - Add a further server to a line.
 * @base: library base, its semaphore held.
 * @controller: the line's controller.
 * @index: the line at the controller.
 * @flags: the server's INTF_ flags.
 * @server: the server.
 *
 * A server that is on the line already is not added again, but its INTF_UNCHECKED counts: a
 * controller that has its own routine on this line passes the flag on that way.
 *
 * Return: INTERR_OK, also for a server that is on the line already; INTERR_TRIGGER when the
 * line's servers have another trigger; INTERR_NO_MEMORY.
 */
static LONG line_add_server(struct InterruptBase *base, struct InterruptController *controller, ULONG index,
							ULONG flags, struct Interrupt *server)
{
	struct ExecBase *SysBase = base->sysBase;
	struct InterruptLine *line = controller_lines(controller)[index];

	if (((line->flags ^ flags) & INTF_TRIGGER) != 0)
		return INTERR_TRIGGER;
	BOOL isNew = line_find_server(line, server) == NULL;
	if (isNew)
	{
		struct InterruptServer *record = server_alloc(SysBase, server);

		if (record == NULL)
			return INTERR_NO_MEMORY;
		line_insert_server(SysBase, line, record);
	}

	ULONG before = line->flags;

	line->flags |= flags & INTF_UNCHECKED;

	/* The runner calls every server on the list, so only the step from one server to two,
	 * or a line that lost its guard, is news to the controller */
	if ((isNew && line->count == 2) || line->flags != before)
	{
		struct Interrupt *target = line->count == 1 ? ((struct InterruptServer *)line->servers.mlh_Head)->server
													: &line->runner;

		controller->ic_Ops->ico_Retarget(controller, index, line->flags, target);
	}
	return INTERR_OK;
}

/**
 * LibAddInterruptServer() - Add a server to a line.
 * @number: the line, ir_Number of ResolveInterrupt() (D0).
 * @flags: INTF_ flags: the trigger, ir_Flags of ResolveInterrupt(), and INTF_UNCHECKED (D1).
 * @server: the server. Its ln_Pri, as it is now, orders the servers of a line; its node is
 *          not used (A1).
 * @base: library base (A6).
 *
 * From a task. The first server of a line enables it.
 *
 * Return: INTERR_OK, also for a server that is on the line already; INTERR_BAD_ARGUMENT,
 * INTERR_BAD_NUMBER, INTERR_TRIGGER, INTERR_NO_MEMORY, or the controller's error.
 */
LONG LibAddInterruptServer(ULONG number INT_REG("d0"), ULONG flags INT_REG("d1"), struct Interrupt *server INT_REG("a1"),
						   struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	if (server == NULL || server->is_Code == NULL || (flags & ~(INTF_TRIGGER | INTF_UNCHECKED)) != 0)
		return INTERR_BAD_ARGUMENT;

	ObtainSemaphore(&base->lock);
	LONG result = INTERR_BAD_NUMBER;
	struct InterruptController *controller = controller_by_number(base, number);
	if (controller != NULL)
	{
		ULONG index = number - controller->ic_FirstNumber;

		if (controller_lines(controller)[index] == NULL)
			result = line_add_first_server(base, controller, index, flags, server);
		else
			result = line_add_server(base, controller, index, flags, server);
	}
	ReleaseSemaphore(&base->lock);

	if (result != INTERR_OK)
		Kprintf("[int] %s: line %ld: error %ld\n", __func__, number, result);
	return result;
}

/**
 * line_remove_server() - Take a server off a line.
 * @base: library base, its semaphore held.
 * @controller: the line's controller.
 * @index: the line at the controller.
 * @record: the server's record on the line.
 */
static void line_remove_server(struct InterruptBase *base, struct InterruptController *controller, ULONG index,
							   struct InterruptServer *record)
{
	struct ExecBase *SysBase = base->sysBase;
	struct InterruptLine *line = controller_lines(controller)[index];

	if (line->count == 1)
	{
		controller->ic_Ops->ico_Shutdown(controller, index);
		Disable();
		controller_lines(controller)[index] = NULL;
		Enable();
		free_record(SysBase, record, sizeof(*record));
		free_record(SysBase, line, sizeof(*line));
		return;
	}
	if (line->count == 2)
	{
		/* Back to one. The list has two records, so the one that stays is the last if this
		 * one is the first, and the first otherwise. The controller calls its server directly
		 * from now on, and is told before this record leaves the list: the runner, which
		 * walks the list, is then out of use when the list changes */
		struct MinNode *stays = line->servers.mlh_Head == (struct MinNode *)&record->node ? line->servers.mlh_TailPred
																		  : line->servers.mlh_Head;

		controller->ic_Ops->ico_Retarget(controller, index, line->flags, ((struct InterruptServer *)stays)->server);
	}
	Disable();
	Remove(&record->node);
	line->count--;
	Enable();
	free_record(SysBase, record, sizeof(*record));
}

/**
 * LibRemInterruptServer() - Take a server off a line.
 * @number: the line (D0).
 * @server: the server (A1).
 * @base: library base (A6).
 *
 * From a task. When it returns, the server is no longer called. The last server of a line
 * disables it.
 *
 * Return: INTERR_OK, INTERR_BAD_ARGUMENT, INTERR_BAD_NUMBER, or INTERR_NOT_FOUND for a server
 * that is not on the line.
 */
LONG LibRemInterruptServer(ULONG number INT_REG("d0"), struct Interrupt *server INT_REG("a1"),
						   struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	if (server == NULL)
		return INTERR_BAD_ARGUMENT;

	ObtainSemaphore(&base->lock);
	LONG result = INTERR_BAD_NUMBER;
	struct InterruptController *controller = controller_by_number(base, number);
	if (controller != NULL)
	{
		ULONG index = number - controller->ic_FirstNumber;
		const struct InterruptLine *line = controller_lines(controller)[index];
		struct InterruptServer *record = line != NULL ? line_find_server(line, server) : NULL;

		result = INTERR_NOT_FOUND;
		if (record != NULL)
		{
			line_remove_server(base, controller, index, record);
			result = INTERR_OK;
		}
	}
	ReleaseSemaphore(&base->lock);
	return result;
}
