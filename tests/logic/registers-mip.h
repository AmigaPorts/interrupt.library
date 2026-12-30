/* SPDX-License-Identifier: MPL-2.0 */
/*
 * registers-mip.h - included before each of bcm2712-mip.intc's sources in LogicInterrupt, as
 * registers.h is before the other modules': the registers the device tree leads to become a
 * page of RAM (model.c), and a write goes to the model. Its own file, as this module asks for
 * a node's registers with the call the GIC's module uses.
 */
#ifndef INTERRUPT_LOGIC_REGISTERS_MIP_H
#define INTERRUPT_LOGIC_REGISTERS_MIP_H

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* as the module's own header says, before the first exec header */

#include <devtree.h>
#include <iomem.h>
#include <proto/devicetree.h>
#include <resources/devicetree.h>

#include "model.h"

/**
 * registers_of_mip() - DT_GetRegAddress() for bcm2712-mip.intc.
 * @DeviceTreeBase: devicetree.resource.
 * @key: the MIP's node.
 * @index: the entry of its "reg".
 * @address: receives the model's address, on success only.
 * @size: receives the size, or NULL.
 *
 * Return: the resource's answer; DTERR_NOT_FOUND when the model has no more MIPs.
 */
static inline LONG registers_of_mip(APTR DeviceTreeBase, APTR key, ULONG index, APTR *address, ULONG *size)
{
	APTR found = NULL;
	LONG result = DT_GetRegAddress(key, index, &found, size);

	if (result != DTERR_OK)
		return result;
	found = model_map_mip(found);
	if (found == NULL)
		return DTERR_NOT_FOUND;
	*address = found;
	return DTERR_OK;
}

#undef DT_GetRegAddress
#define DT_GetRegAddress(key, index, address, size) registers_of_mip(DeviceTreeBase, (key), (index), (address), (size))

#undef mmio_write32
#define mmio_write32(value, address) model_write32((value), (address))

#endif /* INTERRUPT_LOGIC_REGISTERS_MIP_H */
