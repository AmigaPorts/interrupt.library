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

#include "model.h"

#define DT_GetBaseAddressVirtual(base, key, index) model_map_mip(DT_GetBaseAddressVirtual((base), (key), (index)))

#undef mmio_write32
#define mmio_write32(value, address) model_write32((value), (address))

#endif /* INTERRUPT_LOGIC_REGISTERS_MIP_H */
