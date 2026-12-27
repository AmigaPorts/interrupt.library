// SPDX-License-Identifier: MPL-2.0
/*
 * peekgic.c - what gic-400.intc keeps for a line, for LogicInterrupt. Its own file: the
 * module's header names gic400.library's calls, as the header of legacy.c does.
 */
#include "gic/gic.h"

#include "model.h"

/**
 * gic_base() - Give the module's base.
 *
 * Return: the base, or NULL when the module has not started.
 */
static const struct GicBase *gic_base(void)
{
	return (const struct GicBase *)loader_base(LIBRARY_NAME);
}

/**
 * peek_gic_target() - Tell what the dispatcher calls for a line.
 * @line: the line.
 *
 * Return: the target, or NULL without one.
 */
struct Interrupt *peek_gic_target(ULONG line)
{
	const struct GicBase *gicBase = gic_base();

	return gicBase != NULL && line < gicBase->lines ? gicBase->targets[line] : NULL;
}

/**
 * peek_gic_guard() - Tell a line's storm guard bits.
 * @line: the line.
 *
 * Return: its GIC_GUARD_ bits.
 */
ULONG peek_gic_guard(ULONG line)
{
	const struct GicBase *gicBase = gic_base();

	return gicBase != NULL && line < gicBase->lines ? gicBase->guard[line] : 0;
}
