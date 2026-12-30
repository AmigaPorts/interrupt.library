// SPDX-License-Identifier: MPL-2.0
/*
 * gic_controller.c - the GIC as a controller of interrupt.library: where it is, its start, and
 * the functions the library calls. From emu68-gic400-library, under its MPL-2.0 option.
 *
 * The GIC is shared with Emu68, which switches the distributor on when the Pi starts and takes
 * interrupts of its own through it. The distributor is never switched off here.
 */
#include <exec/memory.h>
#include <hardware/intbits.h>

#include "gic.h"

#include <debug.h>
#include <devtree.h>
#include <iomem.h>

#include <resources/devicetree.h>

#ifdef __INTELLISENSE__
#include <clib/interrupt_protos.h>
#else
#include <proto/interrupt.h>
#endif

static const char controllerName[] = "ARM GIC-400";
static const char dispatcherName[] = "ARM GIC-400 dispatcher";
static const char compatibleName[] = "arm,gic-400"; /* what the GIC's node says in the device tree */
static const char timerName[] = "brcm,bcm2835-system-timer";

/* The entries of the node's "reg" */
#define GIC_REG_DISTRIBUTOR 0u
#define GIC_REG_CPU_INTERFACE 1u

/* The Pi's system timer counts in us. This is the low word of its counter */
#define SYSTEM_TIMER_CLO 0x04u

#define DEVICETREE_CALLS_VERSION 2 /* devicetree.resource has the calls used here from this version on */

#define DISPATCHER_PRIORITY 100 /* on INTB_EXTER, ahead of the CIA's */
#define CPU_68K 0x01u			/* GICD_ITARGETSR: the first CPU, where the 68k runs */

/* A GIC's interrupt specifier: <type number flags> */
#define GIC_CELLS 3u
#define GIC_CELL_TYPE 0u
#define GIC_CELL_NUMBER 1u
#define GIC_CELL_FLAGS 2u
#define GIC_TYPE_SPI 0u /* shared: the number counts from line 32 */
#define GIC_TYPE_PPI 1u /* a CPU's own: from line 16 */

/* The trigger in a specifier's flags, as the device tree bindings number it */
#define DT_IRQ_EDGE_RISING 1u
#define DT_IRQ_EDGE_FALLING 2u
#define DT_IRQ_LEVEL_HIGH 4u
#define DT_IRQ_LEVEL_LOW 8u
#define DT_IRQ_TRIGGER_MASK 0x0Fu

/**
 * gic_find() - Find the GIC's registers and the system timer in the device tree.
 * @gicBase: module base; receives the node, the two addresses and that of the timer's counter.
 *
 * The GIC is the node that says "arm,gic-400" and that a driver may use, as Linux finds it
 * and as interrupt.library finds this module for it. A tree is taken to have one. Its "reg"
 * lists the distributor first, then the CPU interface. Without a timer the GIC works, unguarded.
 *
 * Return: INTERR_OK, or INTERR_DEVTREE when the tree has no GIC-400 the 68k reaches.
 */
static LONG gic_find(struct GicBase *gicBase)
{
	struct ExecBase *SysBase = gicBase->sysBase;
	APTR DeviceTreeBase = OpenResource((CONST_STRPTR) "devicetree.resource");

	if (DeviceTreeBase == NULL || ((const struct Library *)DeviceTreeBase)->lib_Version < DEVICETREE_CALLS_VERSION)
		return INTERR_DEVTREE;

	APTR key = DT_FindKeyByCompatible(NULL, (CONST_STRPTR)compatibleName);
	APTR distributor, cpuInterface, timer;

	if (DT_GetRegAddress(key, GIC_REG_DISTRIBUTOR, &distributor, NULL) != DTERR_OK ||
		DT_GetRegAddress(key, GIC_REG_CPU_INTERFACE, &cpuInterface, NULL) != DTERR_OK)
		return INTERR_DEVTREE;

	gicBase->controller.ic_Key = key;
	gicBase->distributor = distributor;
	gicBase->cpuInterface = cpuInterface;

	APTR timerKey = DT_FindKeyByCompatible(NULL, (CONST_STRPTR)timerName);

	if (DT_GetRegAddress(timerKey, 0, &timer, NULL) == DTERR_OK)
		gicBase->time = (const volatile __le32 *)((UBYTE *)timer + SYSTEM_TIMER_CLO);
	return INTERR_OK;
}

/**
 * gic_start_cpu_interface() - Take over the GIC for the 68k, and hook into level 6.
 * @gicBase: module base, its tables allocated.
 *
 * The distributor keeps its state across a reset of the 68k, so the lines of the drivers before
 * are still enabled and routed: they are taken off the 68k's CPU before its interface comes
 * back on. Emu68 switches that interface off whenever the 68k executes RESET.
 */
static void gic_start_cpu_interface(struct GicBase *gicBase)
{
	struct ExecBase *SysBase = gicBase->sysBase;

	Disable();
	for (u32 line = GIC_FIRST_SPI; line < gicBase->lines; line++)
		gicd_route(gicBase, line, gicd_byte_read(gicBase, GICD_ITARGETSR, line) & (u8)~CPU_68K);

	/* The largest mask the GIC takes; read back it is the first priority never signalled */
	mmio_write32(GICC_PMR_ALLOW_ALL, gicBase->cpuInterface + GICC_PMR);
	gicBase->lowestPriority = mmio_read32(gicBase->cpuInterface + GICC_PMR) & 0xFFu;

	u32 control = mmio_read32(gicBase->cpuInterface + GICC_CTLR);
	control &= ~GICC_CTLR_EOI_MODE_NS; /* GICC_EOIR drops the priority and deactivates */
	control |= GICC_CTLR_ENABLE_GRP1 | GICC_CTLR_FIQ_BYPASS_DIS_GRP1 | GICC_CTLR_IRQ_BYPASS_DIS_GRP1;
	mmio_write32(control, gicBase->cpuInterface + GICC_CTLR);

	/* Emu68 has switched the distributor on already; the bit is set so as not to depend on it */
	mmio_write32(mmio_read32(gicBase->distributor + GICD_CTLR) | GICD_CTLR_ENABLE, gicBase->distributor + GICD_CTLR);

	gicBase->dispatcher.is_Node.ln_Type = NT_INTERRUPT;
	gicBase->dispatcher.is_Node.ln_Pri = DISPATCHER_PRIORITY;
	gicBase->dispatcher.is_Node.ln_Name = (char *)dispatcherName;
	gicBase->dispatcher.is_Data = gicBase;
	gicBase->dispatcher.is_Code = (void (*)(void))gic_dispatch;
	AddIntServer(INTB_EXTER, &gicBase->dispatcher);
	Enable();
}

/**
 * gic_init() - Find the GIC and start it.
 * @gicBase: module base.
 *
 * Return: INTERR_OK, INTERR_DEVTREE, INTERR_NO_MEMORY.
 */
LONG gic_init(struct GicBase *gicBase)
{
	struct ExecBase *SysBase = gicBase->sysBase;
	LONG result = gic_find(gicBase);

	if (result != INTERR_OK)
		return result;

	gicBase->distributorIIDR = mmio_read32(gicBase->distributor + GICD_IIDR);
	gicBase->distributorTyper = mmio_read32(gicBase->distributor + GICD_TYPER);
	gicBase->cpuInterfaceIIDR = mmio_read32(gicBase->cpuInterface + GICC_IIDR);
	gicBase->lines = (GICD_TYPER_IT_LINES_NUMBER(gicBase->distributorTyper) + 1) * 32;
	if (gicBase->lines > GIC_LINES_MAX)
		gicBase->lines = GIC_LINES_MAX; /* the dispatcher's one range check then drops "none" too */

	/* One block: the targets, the storm windows, the guard bytes */
	ULONG bytes = gicBase->lines * (sizeof(struct Interrupt *) + sizeof(struct GicStorm) + sizeof(UBYTE));
	gicBase->targets = AllocMem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
	if (gicBase->targets == NULL)
		return INTERR_NO_MEMORY;
	gicBase->storms = (struct GicStorm *)(gicBase->targets + gicBase->lines);
	gicBase->guard = (UBYTE *)(gicBase->storms + gicBase->lines);

	gic_start_cpu_interface(gicBase);
	Kprintf("[gic] %ld lines, distributor %08lx, CPU interface %08lx\n", gicBase->lines, gicBase->distributor,
			gicBase->cpuInterface);
	return INTERR_OK;
}

/**
 * gic_decode() - Decode <type number flags>.
 * @controller: the GIC (A0).
 * @specifier: the three cells (A1).
 * @cells: how many there are (D0).
 * @route: receives the line and the trigger (A2).
 *
 * Return: INTERR_OK, or INTERR_DEVTREE for a specifier that is not a GIC's.
 */
static LONG gic_decode(struct InterruptController *controller asm("a0"), CONST ULONG *specifier asm("a1"),
					   ULONG cells asm("d0"), struct InterruptRoute *route asm("a2"))
{
	(void)controller;
	if (cells != GIC_CELLS || specifier[GIC_CELL_TYPE] > GIC_TYPE_PPI)
		return INTERR_DEVTREE;

	ULONG first = specifier[GIC_CELL_TYPE] == GIC_TYPE_SPI ? GIC_FIRST_SPI : GIC_FIRST_PPI;
	ULONG flags = 0;

	switch (specifier[GIC_CELL_FLAGS] & DT_IRQ_TRIGGER_MASK)
	{
	case DT_IRQ_EDGE_RISING:
		flags = INTF_EDGE;
		break;
	case DT_IRQ_EDGE_FALLING:
		flags = INTF_EDGE | INTF_ACTIVE_LOW;
		break;
	case DT_IRQ_LEVEL_HIGH:
		break;
	case DT_IRQ_LEVEL_LOW:
		flags = INTF_ACTIVE_LOW;
		break;
	default:
		return INTERR_DEVTREE;
	}
	route->ir_Number = first + specifier[GIC_CELL_NUMBER];
	route->ir_Flags = flags;
	return INTERR_OK;
}

/**
 * gic_guard_bits() - Say whether the storm guard watches a line.
 * @gicBase: module base.
 * @flags: the line's INTF_ flags.
 *
 * Return: GIC_GUARD_ON, or 0 for a line whose servers may answer wrongly, or without a clock.
 */
static UBYTE gic_guard_bits(const struct GicBase *gicBase, ULONG flags)
{
	return gicBase->time != NULL && (flags & INTF_UNCHECKED) == 0 ? GIC_GUARD_ON : 0;
}

/**
 * gic_startup() - Give a line its target and enable it.
 * @controller: the GIC (A0).
 * @line: the line (D0).
 * @flags: its INTF_ flags (D1).
 * @target: what the dispatcher calls for it (A1).
 *
 * Return: INTERR_OK, or INTERR_UNSUPPORTED for a falling edge or a low level, which a GIC
 * does not take.
 */
static LONG gic_startup(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
						struct Interrupt *target asm("a1"))
{
	struct GicBase *gicBase = controller->ic_Data;
	struct ExecBase *SysBase = gicBase->sysBase;

	if ((flags & INTF_ACTIVE_LOW) != 0)
		return INTERR_UNSUPPORTED;

	Disable();
	gicd_bit_write(gicBase, GICD_ICENABLER, line); /* off while it is set up */
	gicBase->targets[line] = target;
	gicBase->guard[line] = gic_guard_bits(gicBase, flags);
	gicBase->storms[line].count = 0;
	gicd_byte_write(gicBase, GICD_IPRIORITYR, line, GIC_DEFAULT_PRIORITY);
	gicd_route(gicBase, line, CPU_68K);
	gicd_set_trigger(gicBase, line, (flags & INTF_EDGE) != 0);
	gicd_bit_write(gicBase, GICD_ISENABLER, line);
	Enable();
	return INTERR_OK;
}

/**
 * gic_shutdown() - Disable a line and forget its target.
 * @controller: the GIC (A0).
 * @line: the line (D0).
 */
static void gic_shutdown(struct InterruptController *controller asm("a0"), ULONG line asm("d0"))
{
	struct GicBase *gicBase = controller->ic_Data;
	struct ExecBase *SysBase = gicBase->sysBase;

	Disable();
	gicd_bit_write(gicBase, GICD_ICENABLER, line);
	gicd_route(gicBase, line, 0);
	gicBase->targets[line] = NULL;
	gicBase->guard[line] = 0;
	Enable();
}

/**
 * gic_retarget() - Call another target for a running line.
 * @controller: the GIC (A0).
 * @line: the line (D0).
 * @flags: its INTF_ flags (D1).
 * @target: what the dispatcher calls from now on (A1).
 */
static void gic_retarget(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
						 struct Interrupt *target asm("a1"))
{
	struct GicBase *gicBase = controller->ic_Data;
	struct ExecBase *SysBase = gicBase->sysBase;

	Disable();
	gicBase->targets[line] = target;
	gicBase->guard[line] = (UBYTE)((gicBase->guard[line] & GIC_GUARD_STORMED) | gic_guard_bits(gicBase, flags));
	Enable();
}

/**
 * gic_get_attr() - Read an attribute of a line.
 * @controller: the GIC (A0).
 * @line: the line (D0).
 * @tag: the INTA_ tag (D1).
 * @value: receives the value (A1).
 *
 * Return: FALSE, @value untouched, for an attribute a GIC line does not have.
 */
static BOOL gic_get_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
						 ULONG *value asm("a1"))
{
	const struct GicBase *gicBase = controller->ic_Data;

	switch (tag)
	{
	case INTA_Enabled:
		*value = (ULONG)gicd_bit_read(gicBase, GICD_ISENABLER, line);
		return TRUE;
	case INTA_Pending:
		*value = (ULONG)gicd_bit_read(gicBase, GICD_ISPENDR, line);
		return TRUE;
	case INTA_Active:
		*value = (ULONG)gicd_bit_read(gicBase, GICD_ISACTIVER, line);
		return TRUE;
	case INTA_Priority:
		*value = gicd_byte_read(gicBase, GICD_IPRIORITYR, line);
		return TRUE;
	case INTA_CPUs:
		*value = gicd_byte_read(gicBase, GICD_ITARGETSR, line);
		return TRUE;
	case INTA_Unclaimed:
		*value = gicBase->storms[line].count;
		return TRUE;
	case INTA_Stormed:
		*value = (gicBase->guard[line] & GIC_GUARD_STORMED) != 0;
		return TRUE;
	default:
		return FALSE;
	}
}

/**
 * gic_set_enabled() - Let a line through or hold it back.
 * @gicBase: module base.
 * @line: the line.
 * @enable: TRUE to let it through, which also ends a storm.
 *
 * A driver may call this for every interrupt, so the storm guard's state is reset under
 * Disable(), two writes on the Amiga's bus, only when there is some: after a ring that nobody
 * claimed. A line whose servers claim their interrupts, and an unchecked one, never has any. A
 * ring that is counted right after the test is left counted, as if the line had been let
 * through a moment earlier.
 */
static void gic_set_enabled(struct GicBase *gicBase, ULONG line, BOOL enable)
{
	struct ExecBase *SysBase = gicBase->sysBase;

	if (!enable)
	{
		gicd_bit_write(gicBase, GICD_ICENABLER, line);
		return;
	}
	if ((gicBase->guard[line] & GIC_GUARD_STORMED) != 0 || gicBase->storms[line].count != 0)
	{
		Disable();
		/* GIC_GUARD_ON stays as it is: an unchecked server may have joined since */
		gicBase->guard[line] &= (UBYTE)~GIC_GUARD_STORMED;
		gicBase->storms[line].count = 0;
		Enable();
	}
	gicd_bit_write(gicBase, GICD_ISENABLER, line);
}

/**
 * gic_set_priority() - Set a line's priority.
 * @gicBase: module base.
 * @line: the line.
 * @priority: the priority, 0 the highest.
 *
 * Return: FALSE, with nothing changed, for a priority the GIC never signals: the line would
 * be silent.
 */
static BOOL gic_set_priority(struct GicBase *gicBase, ULONG line, ULONG priority)
{
	struct ExecBase *SysBase = gicBase->sysBase;

	if (priority >= gicBase->lowestPriority)
		return FALSE;

	Disable();
	gicd_byte_write(gicBase, GICD_IPRIORITYR, line, (u8)priority);
	Enable();
	return TRUE;
}

/**
 * gic_set_cpus() - Set the CPUs a line goes to.
 * @gicBase: module base.
 * @line: the line.
 * @cpus: one bit a CPU, bit 0 the first, on which the 68k runs.
 *
 * Return: FALSE, with nothing changed, for a line that is a CPU's own, which goes to no
 * other, and for a bit beyond the CPUs a GIC can have.
 */
static BOOL gic_set_cpus(struct GicBase *gicBase, ULONG line, ULONG cpus)
{
	struct ExecBase *SysBase = gicBase->sysBase;

	if (line < GIC_FIRST_SPI)
		return FALSE;
	if (cpus >= (1UL << GIC_CPUS_MAX))
		return FALSE;

	Disable();
	gicd_route(gicBase, line, (u8)cpus);
	Enable();
	return TRUE;
}

/**
 * gic_set_attr() - Change an attribute of a line.
 * @controller: the GIC (A0).
 * @line: the line (D0).
 * @tag: the INTA_ tag (D1).
 * @value: its value (D2).
 *
 * Return: FALSE for an attribute that cannot be set, or a value the GIC does not take.
 */
static BOOL gic_set_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
						 ULONG value asm("d2"))
{
	struct GicBase *gicBase = controller->ic_Data;

	switch (tag)
	{
	case INTA_Enabled:
		gic_set_enabled(gicBase, line, value != 0);
		return TRUE;
	case INTA_Pending:
		gicd_bit_write(gicBase, value != 0 ? GICD_ISPENDR : GICD_ICPENDR, line);
		return TRUE;
	case INTA_Active:
		gicd_bit_write(gicBase, value != 0 ? GICD_ISACTIVER : GICD_ICACTIVER, line);
		return TRUE;
	case INTA_Priority:
		return gic_set_priority(gicBase, line, value);
	case INTA_CPUs:
		return gic_set_cpus(gicBase, line, value);
	default:
		return FALSE;
	}
}

static const struct InterruptControllerOps gicOps = {
	gic_decode, gic_startup, gic_shutdown, gic_retarget, gic_get_attr, gic_set_attr,
	NULL,		NULL, /* no message interrupts */
};

/**
 * gic_register() - Hand the GIC to interrupt.library.
 * @gicBase: module base; interruptBase is open.
 *
 * A GIC line keeps its own number in the library: the first is 0.
 *
 * Return: INTERR_OK, or the error of AddInterruptController().
 */
LONG gic_register(struct GicBase *gicBase)
{
	struct Library *InterruptBase = gicBase->interruptBase;

	gicBase->controller.ic_Node.ln_Name = (char *)controllerName;
	gicBase->controller.ic_Lines = gicBase->lines;
	gicBase->controller.ic_FirstNumber = 0;
	gicBase->controller.ic_Ops = &gicOps;
	gicBase->controller.ic_Data = gicBase;
	return AddInterruptController(&gicBase->controller);
}
