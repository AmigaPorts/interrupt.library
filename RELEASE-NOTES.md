# Release notes - interrupt.library 2.2

Changes since v2.1.

---

## Note

The five modules work as in 2.1 and only their version is new. An Emu68 with 2.1 in its ROM needs no
update, and drivers built for 2.1 run on both.

---

## For programmers

- **The client headers can be built without the rest of the driver stack.** Set `INTERRUPT_SDK_ONLY`
  and add this repository to your CMake project; only `sfdc` is needed. With an AmigaOS 4 toolchain
  the same target generates the AmigaOS 4 headers. The README shows how.
- **`interrupt.sfd` is installed** in `Developer/sfd`, beside the FD file.
- **A ROM that starts its modules in another order can give `interrupt.library` its own priority:**
  define `LIBRARY_PRIORITY` for that target. The default is still 126.

---

# Release notes - interrupt.library 2.1

The first tagged version.

---

## New features

- **One library for the interrupts of every controller on the board.** A driver finds its device's
  interrupt from the device tree, and several drivers can share a line.
- **Raspberry Pi 4 and CM4:** the interrupt controller they have, through `gic-400.intc`.
- **Raspberry Pi 5:** also the devices of its I/O chip, through `rp1.intc`, and message interrupts
  (MSI-X) for the PCIe slot, through `bcm2712-mip.intc`.
- **Drivers made for `gic400.library` keep working:** a library of that name passes their calls on.

---

## Note

These files are for Emu68 to carry in its ROM: there is nothing to install.
