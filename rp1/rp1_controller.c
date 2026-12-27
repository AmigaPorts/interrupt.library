// SPDX-License-Identifier: MPL-2.0
/*
 * rp1_controller.c - the RP1 as a controller of interrupt.library: what the device tree says
 * of it, and the functions the library calls.
 *
 * What the tree says:
 *
 *     the RP1's node            an interrupt controller with a "raspberrypi,rp1-gpio" child;
 *                               its own "compatible" says only "simple-bus"
 *     its "ranges"              where its peripherals are, and so the interrupt block
 *     the root port above it    "msi-parent": the block of the SoC that takes its messages
 *     that block                "msi-ranges" = <controller specifier count>: the interrupt of
 *                               message 0 at that controller (the GIC), and how many messages
 *                               the block takes; "brcm,msi-offset": the first one it takes
 *
 * One fact is not in the tree: message n carries line n. Emu68 sets the RP1 up that way, as
 * Linux does.
 */
#include <exec/memory.h>

#include "rp1.h"

#include <debug.h>
#include <devtree.h>
#include <iomem.h>

#ifdef __INTELLISENSE__
#include <clib/interrupt_protos.h>
#else
#include <proto/interrupt.h>
#endif

static const char controllerName[] = "RP1";

/* An RP1 line's interrupt specifier: <line type> */
#define RP1_CELLS 2u
#define RP1_CELL_LINE 0u
#define RP1_CELL_TYPE 1u

/* The trigger in a specifier, as the device tree bindings number it */
#define DT_IRQ_EDGE_RISING 1u
#define DT_IRQ_EDGE_FALLING 2u
#define DT_IRQ_LEVEL_HIGH 4u
#define DT_IRQ_LEVEL_LOW 8u
#define DT_IRQ_TRIGGER_MASK 0x0Fu

#define GIC_CELLS 3u	   /* a GIC's specifier is <type number flags>... */
#define GIC_CELL_NUMBER 1u /* ...so its second cell counts the lines; elsewhere the first does */

#define CELL_BYTES sizeof(ULONG)

/**
 * line_set_bits() - Set bits of a line's register, the others untouched.
 * @rp1: the RP1.
 * @line: the line.
 * @bits: RP1_LINE_ bits.
 */
static void line_set_bits(const struct Rp1Controller *rp1, ULONG line, ULONG bits)
{
	mmio_write32(bits, rp1->registers + RP1_REGISTER_SET + RP1_LINE_REGISTER(line));
}

/**
 * line_clear_bits() - Clear bits of a line's register, the others untouched.
 * @rp1: the RP1.
 * @line: the line.
 * @bits: RP1_LINE_ bits.
 */
static void line_clear_bits(const struct Rp1Controller *rp1, ULONG line, ULONG bits)
{
	mmio_write32(bits, rp1->registers + RP1_REGISTER_CLEAR + RP1_LINE_REGISTER(line));
}

/**
 * rp1_decode() - Decode <line type>.
 * @controller: the RP1 (A0).
 * @specifier: the two cells (A1).
 * @cells: how many there are (D0).
 * @route: receives the line and the trigger (A2).
 *
 * Return: INTERR_OK, or INTERR_DEVTREE for a specifier that is not an RP1's.
 */
static LONG rp1_decode(struct InterruptController *controller asm("a0"), CONST ULONG *specifier asm("a1"),
					   ULONG cells asm("d0"), struct InterruptRoute *route asm("a2"))
{
	(void)controller;
	if (cells != RP1_CELLS)
		return INTERR_DEVTREE;

	ULONG flags = 0;

	switch (specifier[RP1_CELL_TYPE] & DT_IRQ_TRIGGER_MASK)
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
	route->ir_Number = specifier[RP1_CELL_LINE];
	route->ir_Flags = flags;
	return INTERR_OK;
}

/**
 * rp1_parent_number() - Find the number of a line's interrupt at the parent.
 * @rp1: the RP1.
 * @line: the line.
 * @number: receives the number, for AddInterruptServer().
 *
 * The parent is found through interrupt.library like any driver's controller, so it need not
 * be a GIC.
 *
 * Return: INTERR_OK; INTERR_BAD_NUMBER for a line whose message the SoC's block does not take;
 * or the error of ResolveInterrupt().
 */
static LONG rp1_parent_number(const struct Rp1Controller *rp1, ULONG line, ULONG *number)
{
	struct Library *InterruptBase = rp1->base->interruptBase;
	ULONG specifier[RP1_PARENT_CELLS_MAX];
	struct InterruptRoute route;

	if (line - rp1->firstMessage >= rp1->messageCount)
		return INTERR_BAD_NUMBER;
	for (ULONG cell = 0; cell < rp1->parentCellCount; cell++)
		specifier[cell] = rp1->parentSpecifier[cell];
	specifier[rp1->parentLineCell] += line;

	LONG result = ResolveInterrupt(rp1->parentKey, specifier, rp1->parentCellCount, &route);
	if (result == INTERR_OK)
		*number = route.ir_Number;
	return result;
}

/**
 * rp1_connect_line() - Put a line's target on its interrupt at the parent, and let the line send.
 * @rp1: the RP1.
 * @line: the line, whose messages are off.
 * @flags: its INTF_ flags.
 * @target: what is to be called when it rings.
 *
 * An edge line's target goes to the parent as it is: nothing of this module runs when the
 * line rings. A level line's goes behind the glue, which acknowledges after it.
 *
 * Return: INTERR_OK, or the error of AddInterruptServer(): the line stays off.
 */
static LONG rp1_connect_line(struct Rp1Controller *rp1, ULONG line, ULONG flags, struct Interrupt *target)
{
	struct Library *InterruptBase = rp1->base->interruptBase;

	struct Rp1Line *lineState = &rp1->lines[line];
	BOOL edge = (flags & INTF_EDGE) != 0;
	struct Interrupt *parentServer = edge ? target : &lineState->glue;

	if (edge)
	{
		line_clear_bits(rp1, line, RP1_LINE_ACK_ENABLE);
	}
	else
	{
		lineState->glueTarget = target;
		line_set_bits(rp1, line, RP1_LINE_ACK_ENABLE);
	}

	/* The messages reach the parent as edges, whatever the line is */
	LONG result = AddInterruptServer(lineState->parentNumber, INTF_EDGE | (flags & INTF_UNCHECKED), parentServer);
	if (result != INTERR_OK)
		return result;
	lineState->parentServer = parentServer;

	/* The acknowledge frees a line that whoever had it before left waiting */
	line_set_bits(rp1, line, RP1_LINE_ACK);
	line_set_bits(rp1, line, RP1_LINE_ENABLE);
	return INTERR_OK;
}

/**
 * rp1_startup() - Set a line's mode from its trigger, connect it to the parent and enable it.
 * @controller: the RP1 (A0).
 * @line: the line (D0).
 * @flags: its INTF_ flags (D1).
 * @target: what is to be called when it rings (A1).
 *
 * A line that Emu68 or a driver before left enabled, in whatever mode, is set up again here.
 *
 * Return: INTERR_OK; INTERR_UNSUPPORTED for a falling edge or a low level; INTERR_BAD_NUMBER
 * for a line without a message; or the parent's error.
 */
static LONG rp1_startup(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
						struct Interrupt *target asm("a1"))
{
	struct Rp1Controller *rp1 = controller->ic_Data;

	if ((flags & INTF_ACTIVE_LOW) != 0)
		return INTERR_UNSUPPORTED;

	LONG result = rp1_parent_number(rp1, line, &rp1->lines[line].parentNumber);
	if (result != INTERR_OK)
		return result;

	line_clear_bits(rp1, line, RP1_LINE_ENABLE);
	result = rp1_connect_line(rp1, line, flags, target);
	if (result != INTERR_OK)
		Kprintf("[rp1] line %ld: no interrupt %ld at the parent: error %ld\n", line, rp1->lines[line].parentNumber, result);
	return result;
}

/**
 * rp1_shutdown() - Stop a line's messages and take its server off the parent.
 * @controller: the RP1 (A0).
 * @line: the line (D0).
 */
static void rp1_shutdown(struct InterruptController *controller asm("a0"), ULONG line asm("d0"))
{
	struct Rp1Controller *rp1 = controller->ic_Data;
	struct Library *InterruptBase = rp1->base->interruptBase;
	struct Rp1Line *lineState = &rp1->lines[line];

	line_clear_bits(rp1, line, RP1_LINE_ENABLE);
	if (lineState->parentServer != NULL)
		RemInterruptServer(lineState->parentNumber, lineState->parentServer);
	lineState->parentServer = NULL;
}

/**
 * rp1_retarget() - Call another target for a running line.
 * @controller: the RP1 (A0).
 * @line: the line (D0).
 * @flags: its INTF_ flags (D1).
 * @target: what is to be called from now on (A1).
 *
 * Level line: the glue stays on the parent and calls the new target from now on.
 *
 * Edge line: the target is on the parent itself. The new one joins it there before the old one
 * leaves: the line's messages stay on, no edge is lost, and for a moment a server may be
 * called twice for one.
 *
 * The parent has to know when a line gets INTF_UNCHECKED, as the storm guard is there.
 */
static void rp1_retarget(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
						 struct Interrupt *target asm("a1"))
{
	struct Rp1Controller *rp1 = controller->ic_Data;
	struct Library *InterruptBase = rp1->base->interruptBase;
	struct Rp1Line *lineState = &rp1->lines[line];

	if ((flags & INTF_EDGE) == 0)
	{
		/* No Disable(): this is one write, so an interrupt sees the old target or the new one,
		 * and the glue never runs while a task does: none is left in the old target after it */
		lineState->glueTarget = target;

		/* The glue is on the parent already, so this adds no server and cannot fail: it only
		 * takes the storm guard off the parent's line */
		if ((flags & INTF_UNCHECKED) != 0)
			AddInterruptServer(lineState->parentNumber, INTF_EDGE | INTF_UNCHECKED, &lineState->glue);
		return;
	}

	LONG result = AddInterruptServer(lineState->parentNumber, INTF_EDGE | (flags & INTF_UNCHECKED), target);
	if (result != INTERR_OK)
	{
		Kprintf("[rp1] line %ld: the parent does not take the new target: error %ld\n", line, result);
		return;
	}

	/* The same target again, when only INTF_UNCHECKED is new: it stays */
	if (lineState->parentServer != target)
	{
		RemInterruptServer(lineState->parentNumber, lineState->parentServer);
		lineState->parentServer = target;
	}
}

/**
 * rp1_get_attr() - Read an attribute of a line.
 * @controller: the RP1 (A0).
 * @line: the line (D0).
 * @tag: the INTA_ tag (D1).
 * @value: receives the value (A1).
 *
 * The RP1 itself knows whether a line sends. The rest is asked of the line's interrupt at the
 * parent, which each line has to itself, while the line is on.
 *
 * Return: FALSE, @value untouched, for an attribute the line does not have.
 */
static BOOL rp1_get_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
						 ULONG *value asm("a1"))
{
	const struct Rp1Controller *rp1 = controller->ic_Data;
	struct Library *InterruptBase = rp1->base->interruptBase;
	const struct Rp1Line *lineState = &rp1->lines[line];

	switch (tag)
	{
	case INTA_Enabled:
		*value = (mmio_read32(rp1->registers + RP1_LINE_REGISTER(line)) & RP1_LINE_ENABLE) != 0;
		return TRUE;
	case INTA_Pending:
	case INTA_Active:
	case INTA_Priority:
	case INTA_Unclaimed:
	case INTA_Stormed:
	{
		struct TagItem tags[] = {{tag, (ULONG)value}, {TAG_DONE, 0}};

		return lineState->parentServer != NULL && GetInterruptAttrsA(lineState->parentNumber, tags) == 1;
	}
	default:
		return FALSE;
	}
}

/**
 * rp1_set_attr() - Change an attribute of a line.
 * @controller: the RP1 (A0).
 * @line: the line (D0).
 * @tag: the INTA_ tag (D1).
 * @value: its value (D2).
 *
 * Enabling also enables the line's interrupt at the parent, where a storm guard may have
 * stopped it.
 *
 * Return: FALSE for an attribute that cannot be set on this line.
 */
static BOOL rp1_set_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
						 ULONG value asm("d2"))
{
	const struct Rp1Controller *rp1 = controller->ic_Data;
	struct Library *InterruptBase = rp1->base->interruptBase;
	const struct Rp1Line *lineState = &rp1->lines[line];

	struct TagItem tags[] = {{tag, value}, {TAG_DONE, 0}};

	switch (tag)
	{
	case INTA_Enabled:
		if (value != 0 && lineState->parentServer != NULL)
			SetInterruptAttrsA(lineState->parentNumber, tags);
		if (value != 0)
			line_set_bits(rp1, line, RP1_LINE_ENABLE);
		else
			line_clear_bits(rp1, line, RP1_LINE_ENABLE);
		return TRUE;
	case INTA_Pending:
	case INTA_Active:
	case INTA_Priority:
		return lineState->parentServer != NULL && SetInterruptAttrsA(lineState->parentNumber, tags) == 1;
	default:
		return FALSE;
	}
}

static const struct InterruptControllerOps rp1Ops = {
	rp1_decode, rp1_startup, rp1_shutdown, rp1_retarget, rp1_get_attr, rp1_set_attr,
	NULL,		NULL, /* no message interrupts */
};

/**
 * rp1_find_registers() - Find the 68k address of an RP1's interrupt block.
 * @DeviceTreeBase: devicetree.resource.
 * @node: the RP1's node.
 *
 * The block has no node of its own. It is RP1_INTC_BLOCK bytes into the RP1's peripherals,
 * which start at the first address of the node's "ranges".
 *
 * Return: the address, or NULL when the tree leads to none (an Emu68 without 68k addresses in it).
 */
static UBYTE *rp1_find_registers(APTR DeviceTreeBase, APTR node)
{
	APTR ranges = DT_FindProperty(node, (CONST_STRPTR) "ranges");
	ULONG addressCells = DT_GetPropertyValueULONG(DeviceTreeBase, node, "#address-cells", 0);

	if (ranges == NULL || addressCells == 0 || DT_GetPropLen(ranges) < addressCells * CELL_BYTES)
		return NULL;

	u64 peripheralsAddress = DT_GetNumber((const __be32 *)DT_GetPropValue(ranges), addressCells);

	return DT_GetBusAddressVirtual(DeviceTreeBase, node, peripheralsAddress + RP1_INTC_BLOCK, RP1_INTC_BYTES);
}

/**
 * rp1_find_parent() - Read where an RP1's messages end.
 * @DeviceTreeBase: devicetree.resource.
 * @root: the tree's root.
 * @node: the RP1's node.
 * @rp1: receives the parent controller, the specifier of message 0 there, and which messages
 *       the SoC's block takes.
 *
 * The RP1 sends a message by a write to a block of the SoC, the MIP, which turns message n into
 * an interrupt of the GIC. The way there in the tree of a Pi 5:
 *
 *     the RP1's node
 *       its parent: the root port      msi-parent = <&mip0>
 *         mip0, the MIP                msi-ranges = <&gic  0 128 1  64>
 *                                      brcm,msi-offset = <0>
 *           gic                        #interrupt-cells = <3>
 *
 * "msi-ranges" reads: the controller; the specifier of message 0 there, as many cells as that
 * controller's "#interrupt-cells" says (here shared interrupt 128, rising edge); how many
 * messages the block takes. So line 31 of the RP1, message 31, is shared interrupt 159.
 *
 * Return: FALSE when the tree does not say.
 */
static BOOL rp1_find_parent(APTR DeviceTreeBase, APTR root, APTR node, struct Rp1Controller *rp1)
{
	/* From the RP1 up to its root port, and from there to the block that takes the messages */
	APTR rootPort = DT_GetParent(node);
	ULONG msiParent = DT_GetPropertyValueULONG(DeviceTreeBase, rootPort, "msi-parent", 0);
	APTR msiBlock = DT_FindByPHandle(DeviceTreeBase, root, msiParent);
	APTR msiRanges = msiBlock != NULL ? DT_FindProperty(msiBlock, (CONST_STRPTR) "msi-ranges") : NULL;

	/* The controller and the count are there in any case; how long the specifier between them
	 * is, only the controller's node tells */
	if (msiRanges == NULL || DT_GetPropLen(msiRanges) < 2 * CELL_BYTES)
		return FALSE;

	/* The property may have several ranges. Only the first is used */
	const ULONG *firstRange = (const ULONG *)DT_GetPropValue(msiRanges);

	/* The interrupt parent: the controller the messages end at, on a Pi 5 the GIC. Not the
	 * parent of a node in the tree, as the root port is the RP1's */
	APTR parentNode = DT_FindByPHandle(DeviceTreeBase, root, firstRange[0]);
	ULONG cellCount = DT_GetPropertyValueULONG(DeviceTreeBase, parentNode, "#interrupt-cells", 0);

	/* Now the length is known: the controller, cellCount cells of specifier, the count */
	if (parentNode == NULL || cellCount == 0 || cellCount > RP1_PARENT_CELLS_MAX ||
		DT_GetPropLen(msiRanges) < (cellCount + 2) * CELL_BYTES)
		return FALSE;

	rp1->parentKey = parentNode;
	rp1->parentCellCount = cellCount;

	/* The cell to add a message's number to, for the specifier of that message */
	rp1->parentLineCell = cellCount == GIC_CELLS ? GIC_CELL_NUMBER : 0;

	/* The specifier starts at firstRange[1], as firstRange[0] is the reference to the controller */
	for (ULONG cell = 0; cell < cellCount; cell++)
		rp1->parentSpecifier[cell] = firstRange[1 + cell];

	/* The count is the cell behind the specifier.
	 * The block takes messages firstMessage to firstMessage + messageCount - 1. A line outside
	 * them has no interrupt: rp1_parent_number() refuses it */
	rp1->messageCount = firstRange[1 + cellCount];
	rp1->firstMessage = DT_GetPropertyValueULONG(DeviceTreeBase, msiBlock, "brcm,msi-offset", 0);
	return TRUE;
}

/**
 * rp1_register() - Register one RP1.
 * @base: module base.
 * @DeviceTreeBase: devicetree.resource.
 * @root: the tree's root.
 * @node: the RP1's node.
 */
static void rp1_register(struct Rp1Base *base, APTR DeviceTreeBase, APTR root, APTR node)
{
	struct ExecBase *SysBase = base->sysBase;
	struct Library *InterruptBase = base->interruptBase;
	struct Rp1Controller *rp1 = AllocMem(sizeof(*rp1), MEMF_PUBLIC | MEMF_CLEAR);

	if (rp1 == NULL)
		return;

	rp1->base = base;
	rp1->registers = rp1_find_registers(DeviceTreeBase, node);
	if (rp1->registers == NULL || !rp1_find_parent(DeviceTreeBase, root, node, rp1))
	{
		Kprintf("[rp1] the tree does not lead to the interrupt block, or to where its messages end\n");
		FreeMem(rp1, sizeof(*rp1));
		return;
	}

	/* Now, while the library is not locked: this loads the parent's module if nobody has yet.
	 * When a line starts, the library is locked, and the parent has to be there already */
	ULONG firstNumber = 0;
	LONG result = rp1_parent_number(rp1, rp1->firstMessage, &firstNumber);
	if (result != INTERR_OK)
	{
		Kprintf("[rp1] no controller takes its messages: error %ld\n", result);
		FreeMem(rp1, sizeof(*rp1));
		return;
	}

	for (ULONG line = 0; line < RP1_LINES; line++)
	{
		struct Rp1Line *lineState = &rp1->lines[line];

		lineState->glue.is_Node.ln_Type = NT_INTERRUPT;
		lineState->glue.is_Node.ln_Name = (char *)controllerName;
		lineState->glue.is_Data = lineState;
		lineState->glue.is_Code = (void (*)(void))rp1_level_run;
		lineState->setRegister = (volatile ULONG *)(rp1->registers + RP1_REGISTER_SET + RP1_LINE_REGISTER(line));
		lineState->sysBase = SysBase;
	}
	rp1->controller.ic_Node.ln_Name = (char *)controllerName;
	rp1->controller.ic_Key = node;
	rp1->controller.ic_Lines = RP1_LINES;
	rp1->controller.ic_FirstNumber = INTC_ANY_NUMBER;
	rp1->controller.ic_Ops = &rp1Ops;
	rp1->controller.ic_Data = rp1;
	if (AddInterruptController(&rp1->controller) != INTERR_OK)
	{
		FreeMem(rp1, sizeof(*rp1));
		return;
	}
	rp1->next = base->registered;
	base->registered = rp1;
}

/**
 * rp1_is_registered() - Test whether an RP1 has its controller.
 * @base: module base.
 * @node: the RP1's node.
 *
 * Return: TRUE if an earlier open registered it.
 */
static BOOL rp1_is_registered(const struct Rp1Base *base, APTR node)
{
	for (const struct Rp1Controller *rp1 = base->registered; rp1 != NULL; rp1 = rp1->next)
		if (rp1->controller.ic_Key == node)
			return TRUE;
	return FALSE;
}

/**
 * rp1_register_all() - Register every RP1 of the device tree that has no controller yet.
 * @base: module base; interruptBase is open.
 *
 * An RP1's node says only "simple-bus". It is known by its GPIO block, a child
 * "raspberrypi,rp1-gpio", and by being an interrupt controller that a driver may use. Every open
 * of the module comes here, so an RP1 that could not be registered at one gets its next try at
 * the next.
 */
void rp1_register_all(struct Rp1Base *base)
{
	struct ExecBase *SysBase = base->sysBase;
	APTR DeviceTreeBase = OpenResource((CONST_STRPTR) "devicetree.resource");
	APTR root = DeviceTreeBase != NULL ? DT_OpenKey((CONST_STRPTR) "/") : NULL;

	if (root == NULL)
		return;

	APTR gpio = NULL;
	while ((gpio = DT_FindCompatible(DeviceTreeBase, gpio, (CONST_STRPTR) "raspberrypi,rp1-gpio", DT_STATUS_ANY)) != NULL)
	{
		APTR node = DT_GetParent(gpio);

		if (node != NULL && DT_FindProperty(node, (CONST_STRPTR) "interrupt-controller") != NULL &&
			DT_IsAvailable(DeviceTreeBase, node) && !rp1_is_registered(base, node))
			rp1_register(base, DeviceTreeBase, root, node);
	}
	DT_CloseKey(root);
}
