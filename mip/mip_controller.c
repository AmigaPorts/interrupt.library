// SPDX-License-Identifier: MPL-2.0
/*
 * mip_controller.c - a MIP as a controller of interrupt.library: what the device tree says of
 * it, and the functions the library calls.
 *
 * What the tree says of a MIP ("brcm,bcm2712-mip"), with the values of a Pi 5's MIP1:
 *
 *     "reg"               two entries: its registers, and the PCI address a device writes its
 *                         messages to, which the root port passes on to the MIP
 *     "msi-ranges"        <&gic  0 247 1  8>: the controller its messages end at; the
 *                         specifier there of the interrupt for value 0, here shared interrupt
 *                         247, rising edge; how many messages the MIP takes
 *     "brcm,msi-offset"   <8>: the value a device writes for the first message; 0 without it
 *
 * A line of this controller is one message, and three numbers belong to it:
 *
 *     line                             0    1    2  ...    7
 *     value, "brcm,msi-offset" + line  8    9   10  ...   15     what the device writes
 *     shared interrupt, 247 + value  255  256  257  ...  262     where it arrives at the GIC
 *
 * No specifier of the tree names a line: a driver gets its lines from
 * AllocInterruptMessages(), with the node as the key.
 *
 * In this file "the MIP" is the hardware. A "block" is several messages in a row for one
 * device (INTMF_BLOCK).
 */
#include <exec/memory.h>

#include "mip.h"

#include <bits.h>
#include <debug.h>
#include <devtree.h>
#include <iomem.h>

#ifdef __INTELLISENSE__
#include <clib/interrupt_protos.h>
#else
#include <proto/interrupt.h>
#endif

static const char controllerName[] = "MIP";
static const char compatibleName[] = "brcm,bcm2712-mip";

#define GIC_CELLS 3u	   /* a GIC's specifier is <type number flags>... */
#define GIC_CELL_NUMBER 1u /* ...so its second cell counts the lines; elsewhere the first does */

#define CELL_BYTES sizeof(ULONG)

#define MIP_REG_ENTRY_REGISTERS 0u /* the entry of "reg" with the registers */
#define MIP_REG_ENTRY_ADDRESS 1u   /* the one with the address for the devices */

/* The Devicetree Specification's defaults for a bus that does not state them */
#define DT_DEFAULT_ADDRESS_CELLS 2u
#define DT_DEFAULT_SIZE_CELLS 1u

/**
 * line_is_free() - Test whether a line can be handed out.
 * @mip: the MIP.
 * @line: the line.
 *
 * Return: TRUE unless the line is set aside for a device.
 */
static BOOL line_is_free(const struct MipController *mip, ULONG line)
{
	return (mip->setAside[line / MIP_WORD_BITS] & 1UL << line % MIP_WORD_BITS) == 0;
}

/**
 * line_set_aside() - Set a line aside for a device.
 * @mip: the MIP.
 * @line: the line.
 */
static void line_set_aside(struct MipController *mip, ULONG line)
{
	mip->setAside[line / MIP_WORD_BITS] |= 1UL << line % MIP_WORD_BITS;
}

/**
 * line_give_back() - Make a line free again.
 * @mip: the MIP.
 * @line: the line.
 */
static void line_give_back(struct MipController *mip, ULONG line)
{
	mip->setAside[line / MIP_WORD_BITS] &= ~(1UL << line % MIP_WORD_BITS);
}

/**
 * lines_are_free() - Test whether lines that follow each other are all free.
 * @mip: the MIP.
 * @first: the first line.
 * @count: how many. The MIP has them all.
 *
 * Return: TRUE if none is set aside.
 */
static BOOL lines_are_free(const struct MipController *mip, ULONG first, ULONG count)
{
	for (ULONG line = first; line < first + count; line++)
	{
		if (!line_is_free(mip, line))
			return FALSE;
	}
	return TRUE;
}

/**
 * message_describe() - Say what a device has to write to make a line ring.
 * @mip: the MIP.
 * @line: the line.
 * @message: receives the line, its trigger, and the address and the value to write.
 */
static void message_describe(const struct MipController *mip, ULONG line, struct InterruptMessage *message)
{
	message->im_Number = line;
	message->im_Flags = INTF_EDGE;
	message->im_AddressHigh = mip->addressHigh;
	message->im_AddressLow = mip->addressLow;
	message->im_Data = mip->firstValue + line;
}

/**
 * mip_alloc_block() - Set aside lines that follow each other, for a device that needs a block.
 * @mip: the MIP.
 * @count: how many lines, a power of two.
 * @messages: receives them, the first line's first.
 *
 * What a block is. A device with MSI-X is told an address and a value for each message, and
 * any free lines do. A device with plain MSI is told one value only, that of its message 0.
 * For message n it writes that value with n in the low bits, which it sets itself. So the
 * device's messages must be lines that follow each other, and the value of the first must
 * have those low bits clear: it must be a multiple of @count.
 *
 * Where a block can start. Line n of a MIP has the value firstValue + n, so the rule is
 * about the value, not about the line's number. Two examples for a block of 4:
 *
 *     firstValue 8:  line   0  1  2  3  4  5  6  7
 *                    value  8  9 10 11 12 13 14 15     starts: line 0 (8) and line 4 (12)
 *
 *     firstValue 6:  line   0  1  2  3  4  5  6  7
 *                    value  6  7  8  9 10 11 12 13     starts: line 2 (8) and line 6 (12)
 *
 * The function takes the lowest start at which all @count lines are free.
 *
 * Return: INTERR_OK, or INTERR_NO_MESSAGES when no such start has @count free lines: then
 * no line is set aside.
 */
static LONG mip_alloc_block(struct MipController *mip, ULONG count, struct InterruptMessage *messages)
{
	for (ULONG first = 0; first + count <= mip->controller.ic_Lines; first++)
	{
		BOOL startsBlock = (mip->firstValue + first) % count == 0;

		if (!startsBlock || !lines_are_free(mip, first, count))
			continue;

		for (ULONG index = 0; index < count; index++)
		{
			line_set_aside(mip, first + index);
			message_describe(mip, first + index, &messages[index]);
		}
		return INTERR_OK;
	}
	return INTERR_NO_MESSAGES;
}

/**
 * mip_alloc_messages() - Set free lines aside and say what a device is to write for each.
 * @controller: the MIP (A0).
 * @count: how many (D0).
 * @flags: INTMF_ flags (D1).
 * @messages: receives them (A1).
 *
 * Return: INTERR_OK, or INTERR_NO_MESSAGES when fewer are free: then none is set aside.
 */
static LONG mip_alloc_messages(struct InterruptController *controller asm("a0"), ULONG count asm("d0"),
							   ULONG flags asm("d1"), struct InterruptMessage *messages asm("a1"))
{
	struct MipController *mip = controller->ic_Data;

	if ((flags & INTMF_BLOCK) != 0)
		return mip_alloc_block(mip, count, messages);

	/* Single messages: any free lines do, and they need not follow each other.
	 *
	 * All or none, so count the free lines before any is taken */
	ULONG freeLines = 0;

	for (ULONG line = 0; line < controller->ic_Lines; line++)
	{
		if (line_is_free(mip, line))
			freeLines++;
	}
	if (freeLines < count)
		return INTERR_NO_MESSAGES;

	/* Enough are free: take the lowest ones, in order. messages[taken] is the next to fill in */
	ULONG taken = 0;

	for (ULONG line = 0; taken < count; line++)
	{
		if (!line_is_free(mip, line))
			continue;
		line_set_aside(mip, line);
		message_describe(mip, line, &messages[taken]);
		taken++;
	}
	return INTERR_OK;
}

/**
 * mip_free_message() - Make a line free again, for the next AllocInterruptMessages().
 * @controller: the MIP (A0).
 * @line: the line, which has no server (D0).
 */
static void mip_free_message(struct InterruptController *controller asm("a0"), ULONG line asm("d0"))
{
	line_give_back(controller->ic_Data, line);
}

/**
 * mip_decode() - Refuse a specifier: the tree has none for a MIP.
 * @controller: the MIP (A0).
 * @specifier: the cells (A1).
 * @cells: how many there are (D0).
 * @route: untouched (A2).
 *
 * Return: INTERR_DEVTREE.
 */
static LONG mip_decode(struct InterruptController *controller asm("a0"), CONST ULONG *specifier asm("a1"),
					   ULONG cells asm("d0"), struct InterruptRoute *route asm("a2"))
{
	(void)controller;
	(void)specifier;
	(void)cells;
	(void)route;
	return INTERR_DEVTREE;
}

/**
 * mip_parent_number() - Find the number of a line's interrupt at the parent.
 * @mip: the MIP.
 * @line: the line.
 * @number: receives the number, for AddInterruptServer().
 *
 * The parent is found through interrupt.library like any driver's controller, so it need not
 * be a GIC.
 *
 * Return: INTERR_OK, or the error of ResolveInterrupt().
 */
static LONG mip_parent_number(const struct MipController *mip, ULONG line, ULONG *number)
{
	struct Library *InterruptBase = mip->base->interruptBase;
	ULONG specifier[MIP_PARENT_CELLS_MAX];
	struct InterruptRoute route;

	/* The specifier of value 0, moved on by this line's value */
	for (ULONG cell = 0; cell < mip->parentCellCount; cell++)
		specifier[cell] = mip->parentSpecifier[cell];
	specifier[mip->parentLineCell] += mip->firstValue + line;

	LONG result = ResolveInterrupt(mip->parentKey, specifier, mip->parentCellCount, &route);
	if (result == INTERR_OK)
		*number = route.ir_Number;
	return result;
}

/**
 * mip_startup() - Put a line's target on the message's interrupt at the parent.
 * @controller: the MIP (A0).
 * @line: the line (D0).
 * @flags: its INTF_ flags (D1).
 * @target: what is to be called when the message arrives (A1).
 *
 * The target goes to the parent as it is, and the parent enables its line. A message is an
 * edge there, whatever @flags say of the trigger.
 *
 * Return: INTERR_OK; INTERR_BAD_NUMBER for a line that nobody has set aside; or the parent's
 * error.
 */
static LONG mip_startup(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
						struct Interrupt *target asm("a1"))
{
	struct MipController *mip = controller->ic_Data;
	struct Library *InterruptBase = mip->base->interruptBase;
	struct MipLine *lineState = &mip->lines[line];

	/* Only a line from AllocInterruptMessages() has a device that rings it */
	if (line_is_free(mip, line))
		return INTERR_BAD_NUMBER;

	LONG result = mip_parent_number(mip, line, &lineState->parentNumber);
	if (result == INTERR_OK)
		result = AddInterruptServer(lineState->parentNumber, INTF_EDGE | (flags & INTF_UNCHECKED), target);
	if (result != INTERR_OK)
	{
		Kprintf("[mip] line %ld: no interrupt at the parent: error %ld\n", line, result);
		return result;
	}
	lineState->parentServer = target;
	return INTERR_OK;
}

/**
 * mip_shutdown() - Take a line's target off the parent, which disables its line.
 * @controller: the MIP (A0).
 * @line: the line (D0).
 */
static void mip_shutdown(struct InterruptController *controller asm("a0"), ULONG line asm("d0"))
{
	struct MipController *mip = controller->ic_Data;
	struct Library *InterruptBase = mip->base->interruptBase;
	struct MipLine *lineState = &mip->lines[line];

	if (lineState->parentServer != NULL)
		RemInterruptServer(lineState->parentNumber, lineState->parentServer);
	lineState->parentServer = NULL;
}

/**
 * mip_retarget() - Call another target for a running line.
 * @controller: the MIP (A0).
 * @line: the line (D0).
 * @flags: its INTF_ flags (D1).
 * @target: what is to be called from now on (A1).
 *
 * The new target joins the old one at the parent before that one leaves: no message is lost,
 * and for a moment a server may be called twice for one.
 *
 * The parent has to know when a line gets INTF_UNCHECKED, as the storm guard is there.
 */
static void mip_retarget(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG flags asm("d1"),
						 struct Interrupt *target asm("a1"))
{
	struct MipController *mip = controller->ic_Data;
	struct Library *InterruptBase = mip->base->interruptBase;
	struct MipLine *lineState = &mip->lines[line];

	LONG result = AddInterruptServer(lineState->parentNumber, INTF_EDGE | (flags & INTF_UNCHECKED), target);
	if (result != INTERR_OK)
	{
		Kprintf("[mip] line %ld: the parent does not take the new target: error %ld\n", line, result);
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
 * mip_get_attr() - Read an attribute of a line.
 * @controller: the MIP (A0).
 * @line: the line (D0).
 * @tag: the INTA_ tag (D1).
 * @value: receives the value (A1).
 *
 * The MIP keeps nothing for a line: every attribute is that of the message's interrupt at
 * the parent, which the line has to itself while it has a server.
 *
 * Return: FALSE, @value untouched, for an attribute the line does not have, and for a line
 * without a server.
 */
static BOOL mip_get_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
						 ULONG *value asm("a1"))
{
	const struct MipController *mip = controller->ic_Data;
	struct Library *InterruptBase = mip->base->interruptBase;
	const struct MipLine *lineState = &mip->lines[line];

	switch (tag)
	{
	case INTA_Enabled:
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
 * mip_set_attr() - Change an attribute of a line: that of its interrupt at the parent.
 * @controller: the MIP (A0).
 * @line: the line (D0).
 * @tag: the INTA_ tag (D1).
 * @value: its value (D2).
 *
 * May be called from an interrupt, as the parent's call may. A message that arrives while
 * the line is held back waits at the parent and rings when the line is let through.
 *
 * Return: FALSE for an attribute that cannot be set on this line, and for a line without a
 * server.
 */
static BOOL mip_set_attr(struct InterruptController *controller asm("a0"), ULONG line asm("d0"), ULONG tag asm("d1"),
						 ULONG value asm("d2"))
{
	const struct MipController *mip = controller->ic_Data;
	struct Library *InterruptBase = mip->base->interruptBase;
	const struct MipLine *lineState = &mip->lines[line];
	struct TagItem tags[] = {{tag, value}, {TAG_DONE, 0}};

	switch (tag)
	{
	case INTA_Enabled:
	case INTA_Pending:
	case INTA_Active:
	case INTA_Priority:
		return lineState->parentServer != NULL && SetInterruptAttrsA(lineState->parentNumber, tags) == 1;
	default:
		return FALSE;
	}
}

static const struct InterruptControllerOps mipOps = {
	mip_decode,	  mip_startup,	mip_shutdown,		mip_retarget,
	mip_get_attr, mip_set_attr, mip_alloc_messages, mip_free_message,
};

/**
 * mip_find_address() - Read the PCI address a device writes its messages to.
 * @DeviceTreeBase: devicetree.resource.
 * @node: the MIP's node.
 * @mip: receives the address.
 *
 * It is the address in the second entry of "reg", as it stands there: an address on the PCI
 * bus, which nothing translates.
 *
 * Return: FALSE when "reg" has no second entry.
 */
static BOOL mip_find_address(APTR DeviceTreeBase, APTR node, struct MipController *mip)
{
	APTR bus = DT_GetParent(node);
	ULONG addressCells = DT_GetPropertyValueULONG(DeviceTreeBase, bus, "#address-cells", DT_DEFAULT_ADDRESS_CELLS);
	ULONG sizeCells = DT_GetPropertyValueULONG(DeviceTreeBase, bus, "#size-cells", DT_DEFAULT_SIZE_CELLS);
	ULONG entryCells = addressCells + sizeCells; /* an entry of "reg" is <address size> */
	APTR reg = DT_FindProperty(node, (CONST_STRPTR) "reg");

	if (reg == NULL || addressCells == 0 || DT_GetPropLen(reg) < (MIP_REG_ENTRY_ADDRESS + 1) * entryCells * CELL_BYTES)
		return FALSE;

	const __be32 *cells = (const __be32 *)DT_GetPropValue(reg);
	u64 address = DT_GetNumber(cells + MIP_REG_ENTRY_ADDRESS * entryCells, addressCells);

	mip->addressHigh = u64_hi32(address);
	mip->addressLow = u64_lo32(address);
	return TRUE;
}

/**
 * mip_set_line_count() - Give the controller one line for each message.
 * @mip: the MIP.
 * @messageCount: how many messages the tree says it takes.
 *
 * Return: FALSE for none, or for more than a MIP has.
 */
static BOOL mip_set_line_count(struct MipController *mip, ULONG messageCount)
{
	if (messageCount == 0 || messageCount > MIP_MESSAGES_MAX)
		return FALSE;
	mip->controller.ic_Lines = messageCount;
	return TRUE;
}

/**
 * mip_find_parent() - Read where a MIP's messages end, and how many it takes.
 * @DeviceTreeBase: devicetree.resource.
 * @root: the tree's root.
 * @node: the MIP's node.
 * @mip: receives the parent controller, the specifier of value 0 there, the count of lines and
 *       the value of line 0.
 *
 * The start of this file explains "msi-ranges". Its specifier has as many cells as the
 * "#interrupt-cells" of the controller it names.
 *
 * Return: FALSE when the tree does not say, or names more messages than a MIP has.
 */
static BOOL mip_find_parent(APTR DeviceTreeBase, APTR root, APTR node, struct MipController *mip)
{
	APTR msiRanges = DT_FindProperty(node, (CONST_STRPTR) "msi-ranges");

	/* The controller and the count are there in any case; how long the specifier between them
	 * is, only the controller's node tells */
	if (msiRanges == NULL || DT_GetPropLen(msiRanges) < 2 * CELL_BYTES)
		return FALSE;

	/* The property may have several ranges. Only the first is used */
	const ULONG *firstRange = (const ULONG *)DT_GetPropValue(msiRanges);

	/* The interrupt parent: the controller the messages end at, on a Pi 5 the GIC. Not the
	 * parent of a node in the tree */
	APTR parentNode = DT_FindByPHandle(DeviceTreeBase, root, firstRange[0]);
	ULONG cellCount = DT_GetPropertyValueULONG(DeviceTreeBase, parentNode, "#interrupt-cells", 0);

	/* Now the length is known: the controller, cellCount cells of specifier, the count */
	if (parentNode == NULL || cellCount == 0 || cellCount > MIP_PARENT_CELLS_MAX ||
		DT_GetPropLen(msiRanges) < (cellCount + 2) * CELL_BYTES)
		return FALSE;

	mip->parentKey = parentNode;
	mip->parentCellCount = cellCount;

	/* The cell to add a message's value to, for the specifier of that message */
	mip->parentLineCell = cellCount == GIC_CELLS ? GIC_CELL_NUMBER : 0;

	/* The specifier starts at firstRange[1], as firstRange[0] is the reference to the controller */
	for (ULONG cell = 0; cell < cellCount; cell++)
		mip->parentSpecifier[cell] = firstRange[1 + cell];

	mip->firstValue = DT_GetPropertyValueULONG(DeviceTreeBase, node, "brcm,msi-offset", 0);

	/* The count is the cell behind the specifier */
	return mip_set_line_count(mip, firstRange[1 + cellCount]);
}

/**
 * mip_setup() - Set the MIP up: every message an edge, for the ARM cores alone.
 * @registers: the MIP's registers.
 *
 * As Linux does (mip_init_domains()). Nothing is masked here for the ARM cores: whether a
 * message gets through is decided at the GIC, which has a line for each.
 */
static void mip_setup(UBYTE *registers)
{
	/* A 1 in a mask holds the message back: none from the ARM cores... */
	mmio_write32(0, registers + MIP_INT_MASKL_HOST);
	mmio_write32(0, registers + MIP_INT_MASKH_HOST);

	/* ...and all from the firmware's processor */
	mmio_write32(MIP_ALL_MESSAGES, registers + MIP_INT_MASKL_VPU);
	mmio_write32(MIP_ALL_MESSAGES, registers + MIP_INT_MASKH_VPU);

	/* A 1 makes the message an edge */
	mmio_write32(MIP_ALL_MESSAGES, registers + MIP_INT_CFGL_HOST);
	mmio_write32(MIP_ALL_MESSAGES, registers + MIP_INT_CFGH_HOST);
}

/**
 * mip_register() - Register one MIP.
 * @base: module base.
 * @DeviceTreeBase: devicetree.resource.
 * @root: the tree's root.
 * @node: the MIP's node.
 */
static void mip_register(struct MipBase *base, APTR DeviceTreeBase, APTR root, APTR node)
{
	struct ExecBase *SysBase = base->sysBase;
	struct Library *InterruptBase = base->interruptBase;
	struct MipController *mip = AllocMem(sizeof(*mip), MEMF_PUBLIC | MEMF_CLEAR);

	if (mip == NULL)
		return;

	mip->base = base;

	UBYTE *registers = DT_GetBaseAddressVirtual(DeviceTreeBase, node, MIP_REG_ENTRY_REGISTERS);

	if (registers == NULL || !mip_find_address(DeviceTreeBase, node, mip) ||
		!mip_find_parent(DeviceTreeBase, root, node, mip))
	{
		Kprintf("[mip] %s: the tree does not lead to the registers, the address or where the messages end\n",
				DT_GetKeyName(node));
		FreeMem(mip, sizeof(*mip));
		return;
	}

	/* Now, while the library is not locked: this loads the parent's module if nobody has yet.
	 * When a line starts, the library is locked, and the parent has to be there already */
	ULONG firstNumber = 0;
	LONG result = mip_parent_number(mip, 0, &firstNumber);
	if (result != INTERR_OK)
	{
		Kprintf("[mip] %s: no controller takes its messages: error %ld\n", DT_GetKeyName(node), result);
		FreeMem(mip, sizeof(*mip));
		return;
	}

	/* Before the controller is registered: from then on another task can get messages from it */
	mip_setup(registers);

	mip->controller.ic_Node.ln_Name = (char *)controllerName;
	mip->controller.ic_Key = node;
	mip->controller.ic_FirstNumber = INTC_ANY_NUMBER;
	mip->controller.ic_Ops = &mipOps;
	mip->controller.ic_Data = mip;
	if (AddInterruptController(&mip->controller) != INTERR_OK)
	{
		FreeMem(mip, sizeof(*mip));
		return;
	}
	mip->next = base->registered;
	base->registered = mip;
	Kprintf("[mip] %s: %ld messages, values from %ld, on interrupt %ld and up\n", DT_GetKeyName(node),
			mip->controller.ic_Lines, mip->firstValue, firstNumber);
}

/**
 * mip_is_registered() - Test whether a MIP has its controller.
 * @base: module base.
 * @node: the MIP's node.
 *
 * Return: TRUE if an earlier open registered it.
 */
static BOOL mip_is_registered(const struct MipBase *base, APTR node)
{
	for (const struct MipController *mip = base->registered; mip != NULL; mip = mip->next)
		if (mip->controller.ic_Key == node)
			return TRUE;
	return FALSE;
}

/**
 * mip_register_all() - Register every MIP a driver may use that has no controller yet.
 * @base: module base; interruptBase is open.
 *
 * A MIP that Emu68 keeps for itself is marked "reserved" and passed over: the RP1's. Every open
 * of the module comes here, so a MIP that could not be registered at one gets its next try at
 * the next.
 */
void mip_register_all(struct MipBase *base)
{
	struct ExecBase *SysBase = base->sysBase;
	APTR DeviceTreeBase = OpenResource((CONST_STRPTR) "devicetree.resource");
	APTR root = DeviceTreeBase != NULL ? DT_OpenKey((CONST_STRPTR) "/") : NULL;

	if (root == NULL)
		return;

	APTR node = NULL;
	while ((node = DT_FindCompatible(DeviceTreeBase, node, (CONST_STRPTR)compatibleName, DT_STATUS_OKAY)) != NULL)
		if (!mip_is_registered(base, node))
			mip_register(base, DeviceTreeBase, root, node);
	DT_CloseKey(root);
}
