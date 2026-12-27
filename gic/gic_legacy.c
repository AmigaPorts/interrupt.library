// SPDX-License-Identifier: MPL-2.0
/*
 * gic_legacy.c - the 21 calls of gic400.library, for the drivers written before
 * interrupt.library. The gic400.library of this component forwards each to the same offset of
 * this module. From emu68-gic400-library, under its MPL-2.0 option.
 *
 * What differs from gic400.library 1.x:
 *
 *   - A line can have several servers. A server goes through interrupt.library, so a second
 *     one no longer gets GIC400_ERR_ALREADY_REGISTERED, unless it asks for another trigger.
 *     Such a server may answer "not mine" for its own interrupt, as nobody read the answer,
 *     so the storm guard leaves its line alone (INTF_UNCHECKED).
 *   - AddIntServerEx() and RemIntServerEx() are for a task. interrupt.library waits for a
 *     semaphore and allocates memory, where 1.x only switched interrupts off: they must not
 *     be called from an interrupt, and not under Forbid() or Disable() by a caller who
 *     counts on these to hold. AddIntServerEx() can answer GIC400_ERR_NO_MEMORY.
 *   - The priority of AddIntServerEx() is written after the line is enabled, which starts at
 *     GIC_DEFAULT_PRIORITY; 1.x wrote it before. It is the line's, not the server's: a
 *     further server's, and that of a server added again, replaces it.
 *   - RemIntServerEx() answers GIC400_ERR_NOT_FOUND for a server that is not on the line,
 *     also when another one is; 1.x answered GIC400_ERR_INVALID_ARGUMENT then.
 *   - Which CPUs a line goes to. When its first server is added, the line goes to the 68k's
 *     CPU (CPU 0) and to no other; when its last is removed, it goes to no CPU at all. 1.x
 *     removed only CPU 0 then, so a CPU that a driver had added with RouteIntToCpu() still
 *     got the line afterwards. Now the driver has to add it again.
 *   - gic400.library opens only where interrupt.library does; 1.x always opened.
 *   - The priorities, the CPUs and the trigger of a line are changed with interrupts off.
 *     1.x read and wrote these registers, which several lines share, without.
 *
 * What interrupt.library does not see, when a line has drivers of both kinds:
 *
 *   - EnableInt() and DisableInt() write the line's bit as they did. EnableInt() enables a
 *     line without a server, which EnableInterrupt() refuses, and does not end a storm:
 *     the storm guard's state stays, and it disables the line again if the storm goes on.
 *   - SetIntTriggerEdge() and SetIntTriggerLevel() change the line at the GIC, and the flags
 *     interrupt.library keeps for it (INTA_Flags, and what a further server is checked
 *     against) stay as they were.
 *
 * interrupt.library has no call for the priority mask, the running priority, the highest
 * pending line, the controller's description and a trigger changed later: a driver that
 * needs one of them calls this module.
 */
#include "gic.h"

#include <debug.h>
#include <iomem.h>

#ifdef __INTELLISENSE__
#include <clib/interrupt_protos.h>
#else
#include <proto/interrupt.h>
#endif

/**
 * line_valid() - Check a line's number.
 * @gicBase: module base.
 * @irq: the line.
 *
 * Return: INTERR_OK, or INTERR_BAD_NUMBER.
 */
static LONG line_valid(const struct GicBase *gicBase, ULONG irq)
{
	return irq < gicBase->lines ? INTERR_OK : INTERR_BAD_NUMBER;
}

/**
 * priority_valid() - Refuse a priority the GIC never signals.
 * @gicBase: module base.
 * @priority: the priority.
 *
 * Return: INTERR_OK, or INTERR_BAD_ARGUMENT from the lowest level up (0xF0 on a Pi 4).
 */
static LONG priority_valid(const struct GicBase *gicBase, UBYTE priority)
{
	return priority < gicBase->lowestPriority ? INTERR_OK : INTERR_BAD_ARGUMENT;
}

/**
 * line_write() - Write a line's bit in a bank of the distributor.
 * @gicBase: module base.
 * @irq: the line.
 * @bank: the bank's first register.
 *
 * Return: INTERR_OK, or INTERR_BAD_NUMBER.
 */
static LONG line_write(const struct GicBase *gicBase, ULONG irq, u32 bank)
{
	LONG result = line_valid(gicBase, irq);

	if (result == INTERR_OK)
		gicd_bit_write(gicBase, bank, irq);
	return result;
}

/**
 * AddIntServerEx() - Add a server to a line.
 * @irq: the line (D0).
 * @priority: its priority, 0 the highest (D1).
 * @edge: TRUE for an edge-triggered line (D2).
 * @interrupt: the server (A1).
 * @gicBase: module base (A6).
 *
 * Return: 0, also for a server that is on the line already, or a negative GIC400_ERR_ code.
 */
LONG AddIntServerEx(ULONG irq asm("d0"), UBYTE priority asm("d1"), BOOL edge asm("d2"),
					struct Interrupt *interrupt asm("a1"), struct GicBase *gicBase asm("a6"))
{
	struct ExecBase *SysBase = gicBase->sysBase;
	struct Library *InterruptBase = gicBase->interruptBase;
	LONG result = line_valid(gicBase, irq);

	if (result == INTERR_OK)
		result = priority_valid(gicBase, priority);
	if (result == INTERR_OK)
		result = AddInterruptServer(irq, (edge ? INTF_EDGE : 0) | INTF_UNCHECKED, interrupt);
	if (result == INTERR_TRIGGER)
		return GIC400_ERR_ALREADY_REGISTERED;
	if (result == INTERR_OK)
	{
		Disable();
		gicd_byte_write(gicBase, GICD_IPRIORITYR, irq, priority);
		Enable();
	}
	return result;
}

/**
 * RemIntServerEx() - Take a server off a line.
 * @irq: the line (D0).
 * @interrupt: the server (A1).
 * @gicBase: module base (A6).
 *
 * Return: 0, or a negative GIC400_ERR_ code.
 */
LONG RemIntServerEx(ULONG irq asm("d0"), struct Interrupt *interrupt asm("a1"), struct GicBase *gicBase asm("a6"))
{
	struct Library *InterruptBase = gicBase->interruptBase;

	return RemInterruptServer(irq, interrupt);
}

/**
 * GetIntStatus() - Read whether a line is pending, active and enabled.
 * @irq: the line (D0).
 * @pending: receives whether it has rung and not been served, or NULL (A1).
 * @active: receives whether it is being served, or NULL (A2).
 * @enabled: receives whether the GIC lets it through, or NULL (A3).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG GetIntStatus(ULONG irq asm("d0"), BOOL *pending asm("a1"), BOOL *active asm("a2"), BOOL *enabled asm("a3"),
				  struct GicBase *gicBase asm("a6"))
{
	LONG result = line_valid(gicBase, irq);

	if (result != INTERR_OK)
		return result;
	if (pending != NULL)
		*pending = gicd_bit_read(gicBase, GICD_ISPENDR, irq);
	if (active != NULL)
		*active = gicd_bit_read(gicBase, GICD_ISACTIVER, irq);
	if (enabled != NULL)
		*enabled = gicd_bit_read(gicBase, GICD_ISENABLER, irq);
	return INTERR_OK;
}

/**
 * EnableInt() - Let a line through.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG EnableInt(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return line_write(gicBase, irq, GICD_ISENABLER);
}

/**
 * DisableInt() - Hold a line back.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG DisableInt(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return line_write(gicBase, irq, GICD_ICENABLER);
}

/**
 * SetIntPriority() - Set a line's priority.
 * @irq: the line (D0).
 * @priority: the priority, 0 the highest (D1).
 * @gicBase: module base (A6).
 *
 * Return: 0, GIC400_ERR_INVALID_IRQ, or GIC400_ERR_INVALID_ARGUMENT for one never signalled.
 */
LONG SetIntPriority(ULONG irq asm("d0"), UBYTE priority asm("d1"), struct GicBase *gicBase asm("a6"))
{
	struct ExecBase *SysBase = gicBase->sysBase;
	LONG result = line_valid(gicBase, irq);

	if (result == INTERR_OK)
		result = priority_valid(gicBase, priority);
	if (result == INTERR_OK)
	{
		Disable();
		gicd_byte_write(gicBase, GICD_IPRIORITYR, irq, priority);
		Enable();
	}
	return result;
}

/**
 * GetIntPriority() - Read a line's priority.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: the priority, or GIC400_ERR_INVALID_IRQ.
 */
LONG GetIntPriority(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	LONG result = line_valid(gicBase, irq);

	return result == INTERR_OK ? (LONG)gicd_byte_read(gicBase, GICD_IPRIORITYR, irq) : result;
}

/**
 * set_trigger() - Set how a line rings.
 * @gicBase: module base.
 * @irq: the line.
 * @edge: TRUE for the rising edge.
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
static LONG set_trigger(const struct GicBase *gicBase, ULONG irq, BOOL edge)
{
	struct ExecBase *SysBase = gicBase->sysBase;
	LONG result = line_valid(gicBase, irq);

	if (result == INTERR_OK)
	{
		Disable();
		gicd_set_trigger(gicBase, irq, edge);
		Enable();
	}
	return result;
}

/**
 * SetIntTriggerEdge() - Make a line ring on its rising edge.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG SetIntTriggerEdge(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return set_trigger(gicBase, irq, TRUE);
}

/**
 * SetIntTriggerLevel() - Make a line ring while it is high.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG SetIntTriggerLevel(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return set_trigger(gicBase, irq, FALSE);
}

/**
 * route() - Add a CPU to those a line goes to, or take it away.
 * @gicBase: module base.
 * @irq: the line.
 * @cpu: the CPU, from 0.
 * @add: TRUE to add it.
 *
 * Return: 0, GIC400_ERR_INVALID_IRQ, GIC400_ERR_INVALID_ARGUMENT for a CPU a GIC does not
 * have, GIC400_ERR_NOT_ROUTABLE for a line that is a CPU's own.
 */
static LONG route(const struct GicBase *gicBase, ULONG irq, UBYTE cpu, BOOL add)
{
	struct ExecBase *SysBase = gicBase->sysBase;
	LONG result = line_valid(gicBase, irq);

	if (result != INTERR_OK)
		return result;
	if (cpu >= GIC_CPUS_MAX)
		return INTERR_BAD_ARGUMENT;
	if (irq < GIC_FIRST_SPI)
		return INTERR_NOT_ROUTABLE;

	Disable();
	u8 cpus = gicd_byte_read(gicBase, GICD_ITARGETSR, irq);
	gicd_route(gicBase, irq, add ? (u8)(cpus | (1u << cpu)) : (u8)(cpus & ~(1u << cpu)));
	Enable();
	return INTERR_OK;
}

/**
 * RouteIntToCpu() - Add a CPU to those a line goes to.
 * @irq: the line (D0).
 * @cpu: the CPU, from 0 (D1).
 * @gicBase: module base (A6).
 *
 * Return: 0, or a negative GIC400_ERR_ code.
 */
LONG RouteIntToCpu(ULONG irq asm("d0"), UBYTE cpu asm("d1"), struct GicBase *gicBase asm("a6"))
{
	return route(gicBase, irq, cpu, TRUE);
}

/**
 * UnrouteIntFromCpu() - Take a CPU from those a line goes to.
 * @irq: the line (D0).
 * @cpu: the CPU, from 0 (D1).
 * @gicBase: module base (A6).
 *
 * Return: 0, or a negative GIC400_ERR_ code.
 */
LONG UnrouteIntFromCpu(ULONG irq asm("d0"), UBYTE cpu asm("d1"), struct GicBase *gicBase asm("a6"))
{
	return route(gicBase, irq, cpu, FALSE);
}

/**
 * QueryIntRoute() - Read the CPUs a line goes to.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: one bit a CPU, or GIC400_ERR_INVALID_IRQ, or GIC400_ERR_NOT_ROUTABLE for a line
 * that is a CPU's own.
 */
LONG QueryIntRoute(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	LONG result = line_valid(gicBase, irq);

	if (result != INTERR_OK)
		return result;
	return irq < GIC_FIRST_SPI ? INTERR_NOT_ROUTABLE : (LONG)gicd_byte_read(gicBase, GICD_ITARGETSR, irq);
}

/**
 * SetIntPending() - Ring a line by software.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG SetIntPending(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return line_write(gicBase, irq, GICD_ISPENDR);
}

/**
 * ClearIntPending() - Forget that a line has rung.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG ClearIntPending(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return line_write(gicBase, irq, GICD_ICPENDR);
}

/**
 * SetIntActive() - Mark a line as being served.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG SetIntActive(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return line_write(gicBase, irq, GICD_ISACTIVER);
}

/**
 * ClearIntActive() - Mark a line as no longer served.
 * @irq: the line (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_IRQ.
 */
LONG ClearIntActive(ULONG irq asm("d0"), struct GicBase *gicBase asm("a6"))
{
	return line_write(gicBase, irq, GICD_ICACTIVER);
}

/**
 * SetPriorityMask() - Set the priority from which lines are held back.
 * @mask: a line is signalled if its priority is below (D0).
 * @gicBase: module base (A6).
 *
 * Return: 0.
 */
LONG SetPriorityMask(UBYTE mask asm("d0"), struct GicBase *gicBase asm("a6"))
{
	mmio_write32(mask, gicBase->cpuInterface + GICC_PMR);
	return INTERR_OK;
}

/**
 * GetPriorityMask() - Read the priority from which lines are held back.
 * @gicBase: module base (A6).
 *
 * Return: the mask.
 */
LONG GetPriorityMask(struct GicBase *gicBase asm("a6"))
{
	return (LONG)(mmio_read32(gicBase->cpuInterface + GICC_PMR) & 0xFFu);
}

/**
 * GetRunningPriority() - Read the priority of the line being served.
 * @gicBase: module base (A6).
 *
 * Return: the priority; the idle value when none is.
 */
LONG GetRunningPriority(struct GicBase *gicBase asm("a6"))
{
	return (LONG)(mmio_read32(gicBase->cpuInterface + GICC_RPR) & 0xFFu);
}

/**
 * GetHighestPending() - Read which pending line has the highest priority.
 * @gicBase: module base (A6).
 *
 * Return: the line; 1022 or 1023 when none is pending.
 */
LONG GetHighestPending(struct GicBase *gicBase asm("a6"))
{
	return (LONG)(mmio_read32(gicBase->cpuInterface + GICC_HPPIR) & GIC_LINE_MASK);
}

/**
 * GetControllerInfo() - Describe the GIC.
 * @info: receives the description (A1).
 * @gicBase: module base (A6).
 *
 * Return: 0, or GIC400_ERR_INVALID_ARGUMENT for a NULL @info.
 */
LONG GetControllerInfo(struct GICInfo *info asm("a1"), struct GicBase *gicBase asm("a6"))
{
	if (info == NULL)
		return INTERR_BAD_ARGUMENT;

	u32 typer = gicBase->distributorTyper;

	info->distributorIIDR = gicBase->distributorIIDR;
	info->distributorTyper = typer;
	info->cpuInterfaceIIDR = gicBase->cpuInterfaceIIDR;
	info->maxIrqs = gicBase->lines;
	info->cpuCount = (UBYTE)(GICD_TYPER_CPUS_NUMBER(typer) + 1);
	info->securityExtensions = (UBYTE)GICD_TYPER_SECURITY_EXTN(typer);
	info->lspiCount = (UBYTE)GICD_TYPER_LSPI(typer);
	return INTERR_OK;
}
