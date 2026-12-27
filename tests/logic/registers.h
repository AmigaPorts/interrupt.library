/* SPDX-License-Identifier: MPL-2.0 */
/*
 * registers.h - included before each of the modules' sources in LogicInterrupt. The addresses
 * the device tree gives are those of hardware, which vamos does not have: each one a module
 * asks for becomes the address of a page of RAM (model.c), which keeps the tree's answer for
 * the test. A write goes to the model, which knows the registers where a 1 sets or clears a
 * bit. A read needs no help, and neither does the assembly, which reads and writes the pages.
 * The clock is the model's too.
 */
#ifndef INTERRUPT_LOGIC_REGISTERS_H
#define INTERRUPT_LOGIC_REGISTERS_H

#define __NOLIBBASE__
#define EXEC_BASE_NAME SysBase /* as the modules' own headers say, before the first exec header */

#include <devtree.h>
#include <iomem.h>
#include <timing.h>

#include "model.h"

/* gic-400.intc alone asks for a node's registers, rp1.intc alone for an address on a bus */
#define DT_GetBaseAddressVirtual(base, key, index) model_map_gic((index), DT_GetBaseAddressVirtual((base), (key), (index)))
#define DT_GetBusAddressVirtual(base, bus, address, bytes) \
	model_map_rp1(DT_GetBusAddressVirtual((base), (bus), (address), (bytes)))
#define DT_GetClock(base, clock) model_clock(clock)

#undef mmio_write32
#define mmio_write32(value, address) model_write32((value), (address))

#endif /* INTERRUPT_LOGIC_REGISTERS_H */
