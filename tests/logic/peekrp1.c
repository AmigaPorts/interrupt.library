// SPDX-License-Identifier: MPL-2.0
/*
 * peekrp1.c - what rp1.intc keeps for a line, for LogicInterrupt. Its own file, as the
 * modules' headers do not go together.
 */
#include "rp1/rp1.h"

#include "model.h"

/**
 * peek_rp1_glue() - Tell whether a server is the glue of one of an RP1's level lines.
 * @controller: an RP1, as interrupt.library lists it.
 * @interrupt: the server.
 *
 * Return: TRUE if it is.
 */
BOOL peek_rp1_glue(const struct InterruptController *controller, const struct Interrupt *interrupt)
{
	const struct Rp1Controller *rp1 = controller->ic_Data;

	for (ULONG line = 0; line < RP1_LINES; line++)
	{
		if (interrupt == &rp1->lines[line].glue)
			return TRUE;
	}
	return FALSE;
}
