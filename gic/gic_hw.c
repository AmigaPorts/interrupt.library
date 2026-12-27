// SPDX-License-Identifier: MPL-2.0
/*
 * gic_hw.c - the registers of the GIC's distributor. From emu68-gic400-library, under its
 * MPL-2.0 option.
 *
 * The distributor keeps each setting of the lines in a bank: a row of 32-bit registers that
 * follow each other, where the line's number chooses the register and the place in it. The
 * headers name a bank by the offset of its first register. There are three shapes:
 *
 *   One bit a line (enabled, pending, active): 32 lines a register. Line n is bit n % 32 of
 *   register n / 32. These banks come in pairs, a "set" and a "clear" one for the same bits:
 *   a 1 written to the one sets the line's bit, a 1 written to the other clears it, and a 0
 *   changes nothing. So one write changes one line and needs no read of the others, and no
 *   Disable(). Both banks of a pair read the same: the bits as they are.
 *
 *   One byte a line (priority, CPUs): 4 lines a register. Line n is byte n % 4 of register
 *   n / 4, the lowest byte first.
 *
 *   Two bits a line (trigger): 16 lines a register. Line n has bits 2 * (n % 16) and the one
 *   above, of register n / 16.
 *
 * The last two have no "set" and "clear": a line is changed by reading the register, changing
 * its part and writing all of it back. Another change to a line of the same register in
 * between would be lost, so the callers of those functions keep interrupts off.
 *
 * mmio_read32() and mmio_write32() do the byte order: the values here are the registers' own.
 */
#include "gic.h"

#include <debug.h>
#include <iomem.h>

#define REGISTER_BYTES 4u /* a register's size: from one register of a bank to the next */

/* How many lines one register holds, in a bank of each shape */
#define LINES_PER_BIT_REGISTER 32u
#define LINES_PER_BYTE_REGISTER 4u
#define LINES_PER_TRIGGER_REGISTER 16u

#define BITS_PER_BYTE 8u
#define BYTE_MASK 0xFFUL
#define TRIGGER_BITS_PER_LINE 2u

/**
 * line_register() - Find the register of a bank that holds a line.
 * @gicBase: module base.
 * @bank: the bank's first register.
 * @line: the line.
 * @linesPerRegister: how many lines a register of this bank holds.
 *
 * Return: the register's address.
 */
static inline UBYTE *line_register(const struct GicBase *gicBase, u32 bank, u32 line, u32 linesPerRegister)
{
	return gicBase->distributor + bank + line / linesPerRegister * REGISTER_BYTES;
}

/**
 * gicd_bit_read() - Read a line's bit in a bank with one bit a line.
 * @gicBase: module base.
 * @bank: the bank's first register: GICD_ISENABLER (is the line enabled), GICD_ISPENDR (is it
 *        pending) or GICD_ISACTIVER (is it being served). The "clear" bank of each reads the same.
 * @line: the line.
 *
 * From a task or an interrupt.
 *
 * Return: TRUE if the bit is set.
 */
BOOL gicd_bit_read(const struct GicBase *gicBase, u32 bank, u32 line)
{
	u32 lineBit = 1UL << (line % LINES_PER_BIT_REGISTER);
	u32 registerValue = mmio_read32(line_register(gicBase, bank, line, LINES_PER_BIT_REGISTER));

	return (registerValue & lineBit) != 0;
}

/**
 * gicd_bit_write() - Set or clear a line's bit in a bank with one bit a line.
 * @gicBase: module base.
 * @bank: the bank's first register, which decides what happens: a "set" bank (GICD_ISENABLER,
 *        GICD_ISPENDR, GICD_ISACTIVER) sets the line's bit, a "clear" bank (GICD_ICENABLER,
 *        GICD_ICPENDR, GICD_ICACTIVER) clears it.
 * @line: the line.
 *
 * Writes a 1 at the line's place and 0 for the 31 other lines of the register, which leaves
 * them as they are. From a task or an interrupt, with no Disable().
 */
void gicd_bit_write(const struct GicBase *gicBase, u32 bank, u32 line)
{
	u32 lineBit = 1UL << (line % LINES_PER_BIT_REGISTER);

	mmio_write32(lineBit, line_register(gicBase, bank, line, LINES_PER_BIT_REGISTER));
}

/**
 * gicd_byte_read() - Read a line's byte in a bank with one byte a line.
 * @gicBase: module base.
 * @bank: the bank's first register: GICD_IPRIORITYR (the line's priority, 0 the highest) or
 *        GICD_ITARGETSR (the CPUs it goes to, one bit a CPU).
 * @line: the line.
 *
 * From a task or an interrupt.
 *
 * Return: the byte.
 */
u8 gicd_byte_read(const struct GicBase *gicBase, u32 bank, u32 line)
{
	/* Where the line's byte starts in its register: byte 0 is bits 7 to 0, byte 1 bits 15 to 8, and so on */
	u32 byteShift = line % LINES_PER_BYTE_REGISTER * BITS_PER_BYTE;
	u32 registerValue = mmio_read32(line_register(gicBase, bank, line, LINES_PER_BYTE_REGISTER));

	return (u8)(registerValue >> byteShift);
}

/**
 * gicd_byte_write() - Write a line's byte in a bank with one byte a line.
 * @gicBase: module base.
 * @bank: the bank's first register: GICD_IPRIORITYR (the line's priority) or GICD_ITARGETSR
 *        (the CPUs it goes to).
 * @line: the line.
 * @value: the byte, which replaces the one there.
 *
 * The register holds three other lines, which are read and written back unchanged. The
 * caller keeps interrupts off from before this call to after it, or a change that somebody
 * else makes to one of those three between the read and the write is undone.
 */
void gicd_byte_write(const struct GicBase *gicBase, u32 bank, u32 line, u8 value)
{
	UBYTE *lineRegister = line_register(gicBase, bank, line, LINES_PER_BYTE_REGISTER);
	u32 byteShift = line % LINES_PER_BYTE_REGISTER * BITS_PER_BYTE; /* where the line's byte starts in it */
	u32 registerValue = mmio_read32(lineRegister);

	registerValue &= ~(BYTE_MASK << byteShift); /* take the old byte out */
	registerValue |= (u32)value << byteShift;	/* put the new one in */
	mmio_write32(registerValue, lineRegister);
}

/**
 * gicd_set_trigger() - Set how a line rings.
 * @gicBase: module base.
 * @line: the line. A software interrupt (below GIC_FIRST_PPI) has a fixed trigger and is left.
 * @edge: TRUE for the rising edge, FALSE for the high level. A GIC has no falling edge and
 *        no low level.
 *
 * Of a line's two bits in GICD_ICFGR only the upper one is the trigger, and only it is
 * changed. The lower one is reserved; in some GICs older than version 1 of the architecture
 * it chose how several CPUs share the line (ARM IHI 0048B.b, GIC architecture version 2.0,
 * section 4.3.13, tables 4-18 and 4-19).
 *
 * The line has to be disabled when this is called: the same section says that the GIC's
 * behaviour is unpredictable if the trigger of an enabled line is changed. gic_startup() does
 * so. SetIntTriggerEdge() and SetIntTriggerLevel() do not, as gic400.library 1.x did not.
 *
 * The register holds fifteen other lines, so the caller keeps interrupts off, as for
 * gicd_byte_write().
 *
 * A GIC may have a line whose trigger is fixed: the write is then ignored. The register is
 * read back, and a debug build says so; the caller is not told.
 */
void gicd_set_trigger(const struct GicBase *gicBase, u32 line, BOOL edge)
{
	if (line < GIC_FIRST_PPI)
		return;

	UBYTE *lineRegister = line_register(gicBase, GICD_ICFGR, line, LINES_PER_TRIGGER_REGISTER);
	/* The upper bit of the line's two, at the line's place in the register */
	u32 edgeBit = GICD_ICFGR_EDGE << (line % LINES_PER_TRIGGER_REGISTER * TRIGGER_BITS_PER_LINE);
	u32 registerValue = mmio_read32(lineRegister);

	mmio_write32(edge ? registerValue | edgeBit : registerValue & ~edgeBit, lineRegister);

	/* Did the GIC take it? Read the bit back and see whether it is what was asked for */
	BOOL isEdgeNow = (mmio_read32(lineRegister) & edgeBit) != 0;
	BOOL wasRefused = edge ? !isEdgeNow : isEdgeNow;
	if (wasRefused)
		Kprintf("[gic] line %ld does not take the trigger %s\n", line, edge ? "edge" : "level");
}

/**
 * gicd_route() - Set the CPUs a line goes to.
 * @gicBase: module base.
 * @line: the line. One below GIC_FIRST_SPI is a CPU's own: its byte in GICD_ITARGETSR cannot
 *        be written, and it is left.
 * @cpus: one bit a CPU, bit 0 the first, on which the 68k runs. It replaces the line's CPUs:
 *        0 sends the line to none.
 *
 * The caller keeps interrupts off, as for gicd_byte_write().
 */
void gicd_route(const struct GicBase *gicBase, u32 line, u8 cpus)
{
	if (line >= GIC_FIRST_SPI)
		gicd_byte_write(gicBase, GICD_ITARGETSR, line, cpus);
}
