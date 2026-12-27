// SPDX-License-Identifier: MPL-2.0
/*
 * messages.c - message interrupts: a device raises one by writing a value to an address (MSI
 * and MSI-X of PCI), and a controller that takes such messages makes a line ring for each.
 *
 * The library hands a request to the controller that a node of the device tree names, the one a
 * bus's "msi-parent" points at, and turns the controller's lines into its own numbers. Which
 * messages are free is the controller's to know.
 */
#include "interrupt_private.h"

/**
 * messages_number() - Turn the lines a controller answered into the library's numbers.
 * @controller: the controller.
 * @count: how many messages.
 * @messages: the messages, im_Number a line of the controller, from 0.
 *
 * Return: FALSE, with the numbers as they were, if one is no line of the controller.
 */
static BOOL messages_number(const struct InterruptController *controller, ULONG count,
							struct InterruptMessage *messages)
{
	for (ULONG index = 0; index < count; index++)
	{
		if (messages[index].im_Number >= controller->ic_Lines)
			return FALSE;
	}
	for (ULONG index = 0; index < count; index++)
		messages[index].im_Number += controller->ic_FirstNumber;
	return TRUE;
}

/**
 * request_valid() - Test the arguments of a request for messages.
 * @key: the controller's node.
 * @count: how many messages.
 * @flags: INTMF_ flags.
 * @messages: where they go.
 *
 * Return: FALSE for a NULL pointer, no message, a flag nobody knows, or a block whose count is
 * no power of two up to INT_MESSAGE_BLOCK_MAX.
 */
static BOOL request_valid(APTR key, ULONG count, ULONG flags, const struct InterruptMessage *messages)
{
	if (key == NULL || messages == NULL || count == 0 || (flags & ~INTMF_BLOCK) != 0)
		return FALSE;
	return (flags & INTMF_BLOCK) == 0 || (count <= INT_MESSAGE_BLOCK_MAX && (count & (count - 1)) == 0);
}

/**
 * messages_take() - Have a controller set messages aside, and number them for the caller.
 * @controller: the controller, which has both functions for messages.
 * @count: how many.
 * @flags: INTMF_ flags.
 * @messages: receives them.
 *
 * The caller holds the semaphore.
 *
 * Return: what the controller answered; INTERR_BAD_NUMBER, with the messages given back as far
 * as they can be named, if it answered a line it does not have.
 */
static LONG messages_take(struct InterruptController *controller, ULONG count, ULONG flags,
						  struct InterruptMessage *messages)
{
	const struct InterruptControllerOps *ops = controller->ic_Ops;
	LONG result = ops->ico_AllocMessages(controller, count, flags, messages);

	if (result != INTERR_OK || messages_number(controller, count, messages))
		return result;

	/* A fault of the controller's module */
	for (ULONG index = 0; index < count; index++)
	{
		if (messages[index].im_Number < controller->ic_Lines)
			ops->ico_FreeMessage(controller, messages[index].im_Number);
	}
	return INTERR_BAD_NUMBER;
}

/**
 * LibAllocInterruptMessages() - Set message interrupts of a controller aside for a device.
 * @key: the node of the controller that takes the messages (A0).
 * @count: how many (D0).
 * @flags: INTMF_ flags (D1).
 * @messages: receives them, @count structures (A1).
 * @base: library base (A6).
 *
 * From a task. All or none: with an error no message is set aside, and @messages holds nothing
 * of use.
 *
 * Return: INTERR_OK; INTERR_BAD_ARGUMENT, also for a block whose count is no power of two up to
 * INT_MESSAGE_BLOCK_MAX; INTERR_NO_CONTROLLER when nobody registered a controller for the node
 * and no module does; INTERR_UNSUPPORTED for a controller without messages; INTERR_NO_MESSAGES
 * when it has fewer free; INTERR_BAD_NUMBER if it answered a line it does not have.
 */
LONG LibAllocInterruptMessages(APTR key INT_REG("a0"), ULONG count INT_REG("d0"), ULONG flags INT_REG("d1"),
							   struct InterruptMessage *messages INT_REG("a1"), struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	if (!request_valid(key, count, flags, messages))
		return INTERR_BAD_ARGUMENT;

	struct InterruptController *controller = controller_find(base, key);
	if (controller == NULL)
		return INTERR_NO_CONTROLLER;
	if (controller->ic_Ops->ico_AllocMessages == NULL || controller->ic_Ops->ico_FreeMessage == NULL)
		return INTERR_UNSUPPORTED;

	ObtainSemaphore(&base->lock);
	LONG result = messages_take(controller, count, flags, messages);
	ReleaseSemaphore(&base->lock);
	return result;
}

/**
 * messages_idle() - Test whether messages are one controller's and have no servers.
 * @controller: the controller of the first.
 * @messages: the messages, with the library's numbers.
 * @count: how many.
 *
 * The caller holds the semaphore.
 *
 * Return: INTERR_OK; INTERR_BAD_NUMBER for a number that is not this controller's; INTERR_BUSY
 * for a line that has a server.
 */
static LONG messages_idle(const struct InterruptController *controller, const struct InterruptMessage *messages,
						  ULONG count)
{
	struct InterruptLine **lines = controller_lines(controller);

	for (ULONG index = 0; index < count; index++)
	{
		ULONG line = messages[index].im_Number - controller->ic_FirstNumber;

		if (line >= controller->ic_Lines)
			return INTERR_BAD_NUMBER;
		if (lines[line] != NULL)
			return INTERR_BUSY;
	}
	return INTERR_OK;
}

/**
 * LibFreeInterruptMessages() - Give message interrupts back to their controller.
 * @messages: what AllocInterruptMessages() filled in, or a part of it; all of one controller (A0).
 * @count: how many (D0).
 * @base: library base (A6).
 *
 * From a task, after the device has been told to send them no more and their servers are
 * removed. All or none.
 *
 * Return: INTERR_OK; INTERR_BAD_ARGUMENT; INTERR_BAD_NUMBER for a number that is not a line of
 * the first message's controller; INTERR_UNSUPPORTED for a controller without messages;
 * INTERR_BUSY while one of the lines has a server.
 */
LONG LibFreeInterruptMessages(CONST struct InterruptMessage *messages INT_REG("a0"), ULONG count INT_REG("d0"),
							  struct InterruptBase *base INT_REG("a6"))
{
	struct ExecBase *SysBase = base->sysBase;

	if (messages == NULL || count == 0)
		return INTERR_BAD_ARGUMENT;

	ObtainSemaphore(&base->lock);
	struct InterruptController *controller = controller_by_number(base, messages[0].im_Number);
	LONG result = INTERR_BAD_NUMBER;

	if (controller != NULL)
		result = controller->ic_Ops->ico_FreeMessage != NULL ? messages_idle(controller, messages, count)
															  : INTERR_UNSUPPORTED;
	for (ULONG index = 0; result == INTERR_OK && index < count; index++)
		controller->ic_Ops->ico_FreeMessage(controller, messages[index].im_Number - controller->ic_FirstNumber);
	ReleaseSemaphore(&base->lock);
	return result;
}
