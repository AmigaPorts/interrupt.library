/* SPDX-License-Identifier: MPL-2.0 */
/*
 * registers.h - included before each of the modules' sources in LogicInterrupt. The addresses
 * the device tree gives are those of hardware, which vamos does not have: each one a module
 * asks for becomes the address of a page of RAM (model.c), which keeps the tree's answer for
 * the test. A write goes to the model, which knows the registers where a 1 sets or clears a
 * bit. A read needs no help, and neither does the assembly, which reads and writes the pages.
 * The system timer is the model's too.
 */
#ifndef INTERRUPT_LOGIC_REGISTERS_H
#define INTERRUPT_LOGIC_REGISTERS_H

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* as the modules' own headers say, before the first exec header */

#include <devtree.h>
#include <iomem.h>
#include <proto/devicetree.h>
#include <resources/devicetree.h>

#include "model.h"

/**
 * registers_of_node() - DT_GetRegAddress() for gic-400.intc, the only one here to ask for a node's registers.
 * @DeviceTreeBase: devicetree.resource.
 * @key: the node: the GIC's or the system timer's.
 * @index: the entry of its "reg".
 * @address: receives the model's address, on success only.
 * @size: receives the size, or NULL.
 *
 * Return: the resource's answer; DTERR_NOT_FOUND for a timer the test has taken away.
 */
static inline LONG registers_of_node(APTR DeviceTreeBase, APTR key, ULONG index, APTR *address, ULONG *size)
{
	APTR found = NULL;
	LONG result = DT_GetRegAddress(key, index, &found, size);

	if (result != DTERR_OK)
		return result;
	found = DT_IsCompatible(key, (CONST_STRPTR) "arm,gic-400") ? model_map_gic(index, found) : model_map_timer();
	if (found == NULL)
		return DTERR_NOT_FOUND;
	*address = found;
	return DTERR_OK;
}

/**
 * registers_on_bus() - DT_GetBusAddress() for rp1.intc, the only one here to ask for an address on a bus.
 * @DeviceTreeBase: devicetree.resource.
 * @bus: the bus's node.
 * @high: the upper half of the address on it.
 * @low: the lower half.
 * @bytes: the size of the block.
 * @address: receives the model's address, on success only.
 *
 * Return: the resource's answer; DTERR_NOT_FOUND when the model has no more RP1s.
 */
static inline LONG registers_on_bus(APTR DeviceTreeBase, APTR bus, ULONG high, ULONG low, ULONG bytes, APTR *address)
{
	APTR found = NULL;
	LONG result = DT_GetBusAddress(bus, high, low, bytes, &found);

	if (result != DTERR_OK)
		return result;
	found = model_map_rp1(found);
	if (found == NULL)
		return DTERR_NOT_FOUND;
	*address = found;
	return DTERR_OK;
}

#undef DT_GetRegAddress
#define DT_GetRegAddress(key, index, address, size) registers_of_node(DeviceTreeBase, (key), (index), (address), (size))
#undef DT_GetBusAddress
#define DT_GetBusAddress(bus, high, low, bytes, address) \
	registers_on_bus(DeviceTreeBase, (bus), (high), (low), (bytes), (address))

#undef mmio_write32
#define mmio_write32(value, address) model_write32((value), (address))

#endif /* INTERRUPT_LOGIC_REGISTERS_H */
