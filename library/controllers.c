// SPDX-License-Identifier: MPL-2.0
/*
 * controllers.c - the list of controllers: who registered, with which numbers.
 */
#include <exec/memory.h>

#include "interrupt_private.h"

#include <debug.h>

/**
 * controller_by_number() - Find the controller that has a line's number.
 * @base: library base.
 * @number: the number.
 *
 * The caller needs neither the semaphore nor Disable(), and an interrupt may call this. The
 * list changes only with interrupts off, so a change happens as a whole between two
 * instructions of this walk. A controller that was added then is found or not. One that was
 * taken out keeps the pointer to its successor, so a walk that stands on it goes on. Its owner
 * has to see that no call for its lines is under way when it frees it, as it has to for the
 * calls that use the controller found here.
 *
 * Return: the controller, or NULL when the number is nobody's.
 */
struct InterruptController *controller_by_number(struct InterruptBase *base, ULONG number)
{
	for (struct MinNode *node = base->controllers.mlh_Head; node->mln_Succ != NULL; node = node->mln_Succ)
	{
		struct InterruptController *controller = (struct InterruptController *)node;

		if (number - controller->ic_FirstNumber < controller->ic_Lines)
			return controller;
	}
	return NULL;
}

/**
 * controller_by_key() - Find the controller of a node of the device tree.
 * @base: library base.
 * @key: the node.
 *
 * The caller holds the semaphore or has interrupts off.
 *
 * Return: the controller, or NULL when nobody registered one for the node.
 */
struct InterruptController *controller_by_key(struct InterruptBase *base, APTR key)
{
	for (struct MinNode *node = base->controllers.mlh_Head; node->mln_Succ != NULL; node = node->mln_Succ)
	{
		struct InterruptController *controller = (struct InterruptController *)node;

		if (controller->ic_Key == key)
			return controller;
	}
	return NULL;
}

/**
 * numbers_free() - Test whether a range of numbers is nobody's yet.
 * @base: library base.
 * @first: the first number.
 * @lines: how many; the range does not pass the highest number.
 *
 * Return: TRUE if no controller has one of them.
 */
static BOOL numbers_free(struct InterruptBase *base, ULONG first, ULONG lines)
{
	for (struct MinNode *node = base->controllers.mlh_Head; node->mln_Succ != NULL; node = node->mln_Succ)
	{
		const struct InterruptController *other = (const struct InterruptController *)node;

		if (first < other->ic_FirstNumber + other->ic_Lines && other->ic_FirstNumber < first + lines)
			return FALSE;
	}
	return TRUE;
}

/**
 * controller_complete() - Test whether a controller has all a caller must fill in.
 * @controller: the controller, or NULL.
 *
 * Return: TRUE if so.
 */
static BOOL controller_complete(const struct InterruptController *controller)
{
	if (controller == NULL || controller->ic_Key == NULL || controller->ic_Lines == 0 || controller->ic_Ops == NULL)
		return FALSE;

	const struct InterruptControllerOps *ops = controller->ic_Ops;

	return ops->ico_Decode != NULL && ops->ico_Startup != NULL && ops->ico_Shutdown != NULL &&
		   ops->ico_Retarget != NULL && ops->ico_GetAttr != NULL && ops->ico_SetAttr != NULL;
}

/**
 * controller_place() - Give a controller its numbers.
 * @base: library base, its semaphore held.
 * @controller: the controller; its ic_FirstNumber is the number wanted, or INTC_ANY_NUMBER.
 *
 * Return: INTERR_OK with ic_FirstNumber set, INTERR_BAD_ARGUMENT for a range that passes the
 * highest number, INTERR_REGISTERED for numbers another controller has.
 */
static LONG controller_place(struct InterruptBase *base, struct InterruptController *controller)
{
	ULONG first = controller->ic_FirstNumber;

	if (first == INTC_ANY_NUMBER)
		first = base->nextNumber;
	if (first + controller->ic_Lines < first || first + controller->ic_Lines > INTC_ANY_NUMBER)
		return INTERR_BAD_ARGUMENT;
	if (!numbers_free(base, first, controller->ic_Lines))
		return INTERR_REGISTERED;

	controller->ic_FirstNumber = first;
	if (first + controller->ic_Lines > base->nextNumber)
		base->nextNumber = first + controller->ic_Lines;
	return INTERR_OK;
}

/**
 * LibAddInterruptController() - Register a controller: ResolveInterrupt() finds it from now on.
 * @controller: the controller, filled in but for ic_Private. It stays its owner's (A0).
 * @base: library base (A6).
 *
 * Return: INTERR_OK with ic_FirstNumber set, or INTERR_BAD_ARGUMENT, INTERR_REGISTERED (the node
 * or the numbers are another controller's), INTERR_NO_MEMORY.
 */
LONG LibAddInterruptController(struct InterruptController *controller INT_REG("a0"),
							   struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	if (!controller_complete(controller))
		return INTERR_BAD_ARGUMENT;

	ObtainSemaphore(&base->lock);
	LONG result = controller_by_key(base, controller->ic_Key) != NULL ? INTERR_REGISTERED
																	   : controller_place(base, controller);
	if (result == INTERR_OK)
	{
		controller->ic_Private = alloc_record(SysBase, controller->ic_Lines * sizeof(struct InterruptLine *));
		if (controller->ic_Private == NULL)
			result = INTERR_NO_MEMORY;
	}
	if (result == INTERR_OK)
	{
		Disable();
		AddTail((struct List *)&base->controllers, &controller->ic_Node);
		Enable();
		Kprintf("[int] %s: %ld lines from %ld\n", controller->ic_Node.ln_Name, controller->ic_Lines,
				controller->ic_FirstNumber);
	}
	ReleaseSemaphore(&base->lock);
	return result;
}

/**
 * controller_has_servers() - Test whether a line of a controller has a server.
 * @controller: the controller.
 *
 * Return: TRUE if one has.
 */
static BOOL controller_has_servers(const struct InterruptController *controller)
{
	struct InterruptLine **lines = controller_lines(controller);

	for (ULONG line = 0; line < controller->ic_Lines; line++)
	{
		if (lines[line] != NULL)
			return TRUE;
	}
	return FALSE;
}

/**
 * LibRemInterruptController() - Take a controller out of the list.
 * @controller: the controller (A0).
 * @base: library base (A6).
 *
 * Return: INTERR_OK, INTERR_BAD_ARGUMENT, INTERR_NOT_FOUND for one that is not registered,
 * INTERR_BUSY while a line of it has a server.
 */
LONG LibRemInterruptController(struct InterruptController *controller INT_REG("a0"),
							   struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	if (controller == NULL || controller->ic_Key == NULL)
		return INTERR_BAD_ARGUMENT;

	ObtainSemaphore(&base->lock);
	LONG result = INTERR_OK;
	if (controller_by_key(base, controller->ic_Key) != controller)
		result = INTERR_NOT_FOUND;
	else if (controller_has_servers(controller))
		result = INTERR_BUSY;
	else
	{
		Disable();
		Remove(&controller->ic_Node);
		Enable();
		free_record(SysBase, controller->ic_Private, controller->ic_Lines * sizeof(struct InterruptLine *));
		controller->ic_Private = NULL;
	}
	ReleaseSemaphore(&base->lock);
	return result;
}

/**
 * LibNextInterruptController() - Go through the controllers.
 * @previous: the one before, or NULL for the first (A0).
 * @base: library base (A6).
 *
 * Return: the next one, or NULL after the last.
 */
struct InterruptController *LibNextInterruptController(struct InterruptController *previous INT_REG("a0"),
													   struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	Disable();
	struct MinNode *node = previous != NULL ? (struct MinNode *)previous->ic_Node.ln_Succ : base->controllers.mlh_Head;
	if (node->mln_Succ == NULL)
		node = NULL;
	Enable();
	return (struct InterruptController *)node;
}
