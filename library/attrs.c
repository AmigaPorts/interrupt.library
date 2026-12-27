// SPDX-License-Identifier: MPL-2.0
/*
 * attrs.c - the attributes of a line, and the two calls that are short for one of them.
 *
 * These calls may come from an interrupt, so they take no semaphore. A driver may make them for
 * every interrupt it serves, to hold its line back and let it through again, so the way of
 * INTA_Enabled takes no Disable() either: each Disable() and Enable() is a write to a register
 * of the Amiga's chip set, a cycle on the Amiga's bus, and costs far more than all the rest of
 * the call. A pair is about 8 us on a Pi 5, where the rest of a mask and an unmask through
 * two controllers is under 1 us.
 *
 * What is read here without Disable() is safe to read so, because the 68k is one CPU and every
 * change is made with interrupts off: a reader sees the state before a change or the state after
 * it, never one half made (interrupt_private.h).
 */
#include "interrupt_private.h"

/**
 * next_tag() - Step through a tag list, as utility.library's NextTagItem() does.
 * @cursor: the place in the list; moved past the tag returned.
 *
 * Return: the next tag with a meaning of its own, or NULL at the end.
 */
static const struct TagItem *next_tag(const struct TagItem **cursor)
{
	const struct TagItem *tag = *cursor;

	while (tag != NULL)
	{
		switch (tag->ti_Tag)
		{
		case TAG_DONE:
			*cursor = NULL;
			return NULL;
		case TAG_MORE:
			tag = (const struct TagItem *)tag->ti_Data;
			break;
		case TAG_IGNORE:
			tag++;
			break;
		case TAG_SKIP:
			tag += tag->ti_Data + 1;
			break;
		default:
			*cursor = tag + 1;
			return tag;
		}
	}
	*cursor = NULL;
	return NULL;
}

/**
 * line_find() - Find a line's controller.
 * @base: library base.
 * @number: the line's number.
 * @index: receives the line at the controller.
 *
 * The list of controllers is walked as it is, without Disable(): see controller_by_number().
 *
 * Return: the controller, or NULL for a number that is nobody's.
 */
static struct InterruptController *line_find(struct InterruptBase *base, ULONG number, ULONG *index)
{
	struct InterruptController *controller = controller_by_number(base, number);

	if (controller != NULL)
		*index = number - controller->ic_FirstNumber;
	return controller;
}

/**
 * line_get() - Answer an attribute the library itself knows.
 * @base: library base.
 * @controller: the line's controller.
 * @index: the line at the controller.
 * @tag: the attribute.
 * @value: receives it.
 *
 * Return: FALSE, @value untouched, for an attribute that is the controller's to answer.
 */
static BOOL line_get(struct InterruptBase *base, struct InterruptController *controller, ULONG index, ULONG tag,
					 ULONG *value)
{
	struct ExecBase *SysBase = base->sysBase;

	switch (tag)
	{
	case INTA_Controller:
		*value = (ULONG)controller;
		return TRUE;
	case INTA_Line:
		*value = index;
		return TRUE;
	case INTA_Servers:
	case INTA_Flags:
	{
		Disable();
		const struct InterruptLine *line = controller_lines(controller)[index];
		ULONG servers = line != NULL ? line->count : 0;
		ULONG flags = line != NULL ? line->flags : 0;
		Enable();
		*value = tag == INTA_Servers ? servers : flags;
		return TRUE;
	}
	default:
		return FALSE;
	}
}

/**
 * line_may_be_set() - Refuse to enable a line that has no server.
 * @base: library base.
 * @controller: the line's controller.
 * @index: the line at the controller.
 * @tag: the attribute to set.
 * @value: its value.
 *
 * Such a line has nobody to clear its device: once it rings, it rings for ever, and no storm
 * guard watches it.
 *
 * The line's place in the table is one pointer, read in one instruction, so no Disable() is
 * needed for it. One would not make the answer last longer either: the line's last server may
 * leave right after it.
 *
 * Return: FALSE for INTA_Enabled, TRUE, on a line without a server.
 */
static BOOL line_may_be_set(struct InterruptController *controller, ULONG index, ULONG tag, ULONG value)
{
	if (tag != INTA_Enabled || value == 0)
		return TRUE;
	return controller_lines(controller)[index] != NULL;
}

/**
 * LibGetInterruptAttrsA() - Read attributes of a line.
 * @number: the line (D0).
 * @tags: INTA_ tags; each ti_Data points to the ULONG that receives the value (A0).
 * @base: library base (A6).
 *
 * From a task or an interrupt.
 *
 * Return: how many tags were answered. A tag the line's controller does not have leaves its
 * ULONG untouched; 0 also for a number that is nobody's.
 */
ULONG LibGetInterruptAttrsA(ULONG number INT_REG("d0"), CONST struct TagItem *tags INT_REG("a0"),
							struct InterruptBase *base INT_REG("a6"))
{
	ULONG index = 0;
	struct InterruptController *controller = line_find(base, number, &index);
	ULONG answered = 0;

	if (controller == NULL)
		return 0;

	const struct TagItem *cursor = tags;
	const struct TagItem *tag;
	while ((tag = next_tag(&cursor)) != NULL)
	{
		ULONG *value = (ULONG *)tag->ti_Data;

		if (value == NULL)
			continue;
		if (line_get(base, controller, index, tag->ti_Tag, value) ||
			controller->ic_Ops->ico_GetAttr(controller, index, tag->ti_Tag, value))
			answered++;
	}
	return answered;
}

/**
 * LibSetInterruptAttrsA() - Change attributes of a line.
 * @number: the line (D0).
 * @tags: INTA_ tags with their values (A0).
 * @base: library base (A6).
 *
 * From a task or an interrupt.
 *
 * Return: how many tags the line's controller took; 0 also for a number that is nobody's.
 * INTA_Enabled, TRUE, is not taken for a line without a server.
 */
ULONG LibSetInterruptAttrsA(ULONG number INT_REG("d0"), CONST struct TagItem *tags INT_REG("a0"),
							struct InterruptBase *base INT_REG("a6"))
{
	ULONG index = 0;
	struct InterruptController *controller = line_find(base, number, &index);
	ULONG taken = 0;

	if (controller == NULL)
		return 0;

	const struct TagItem *cursor = tags;
	const struct TagItem *tag;
	while ((tag = next_tag(&cursor)) != NULL)
	{
		if (line_may_be_set(controller, index, tag->ti_Tag, tag->ti_Data) &&
			controller->ic_Ops->ico_SetAttr(controller, index, tag->ti_Tag, tag->ti_Data))
			taken++;
	}
	return taken;
}

/**
 * line_enable() - Let a line through at its controller, or hold it back.
 * @base: library base.
 * @number: the line.
 * @enable: TRUE to let it through.
 *
 * Return: INTERR_OK, INTERR_BAD_NUMBER, INTERR_NOT_FOUND for enabling a line without a server,
 * or INTERR_UNSUPPORTED from a controller that cannot.
 */
static LONG line_enable(struct InterruptBase *base, ULONG number, BOOL enable)
{
	ULONG index = 0;
	struct InterruptController *controller = line_find(base, number, &index);

	if (controller == NULL)
		return INTERR_BAD_NUMBER;
	if (!line_may_be_set(controller, index, INTA_Enabled, (ULONG)enable))
		return INTERR_NOT_FOUND;
	return controller->ic_Ops->ico_SetAttr(controller, index, INTA_Enabled, (ULONG)enable) ? INTERR_OK
																							 : INTERR_UNSUPPORTED;
}

/**
 * LibEnableInterrupt() - Let a line through again; ends a storm too.
 * @number: the line (D0).
 * @base: library base (A6).
 *
 * From a task or an interrupt. Short for INTA_Enabled, TRUE. A line without a server stays
 * off: nobody would clear its device.
 *
 * Return: INTERR_OK, INTERR_BAD_NUMBER, INTERR_NOT_FOUND, INTERR_UNSUPPORTED.
 */
LONG LibEnableInterrupt(ULONG number INT_REG("d0"), struct InterruptBase *base INT_REG("a6"))
{
	return line_enable(base, number, TRUE);
}

/**
 * LibDisableInterrupt() - Hold a line back at its controller; its servers stay.
 * @number: the line (D0).
 * @base: library base (A6).
 *
 * From a task or an interrupt. Short for INTA_Enabled, FALSE. It holds the line back for
 * every server on it.
 *
 * Return: INTERR_OK, INTERR_BAD_NUMBER, INTERR_UNSUPPORTED.
 */
LONG LibDisableInterrupt(ULONG number INT_REG("d0"), struct InterruptBase *base INT_REG("a6"))
{
	return line_enable(base, number, FALSE);
}
