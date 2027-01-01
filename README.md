# emu68-interrupt-library

> **Status:** in no release. Test builds of Emu68 that embed it run on a CM4 and a Pi 5, with drivers
> of the [driver stack](https://github.com/rondoval/emu68-driver-stack) that call it and older ones
> that go through the `gic400.library` below. The end of this file says
> [what is tested and what is missing](#what-is-tested-and-what-is-missing).

`interrupt.library` version 2 gives an AmigaOS driver under Emu68 one way to hang an Exec
interrupt server on a hardware interrupt, whatever interrupt controller the line belongs to. A
driver passes on what the device tree says about its interrupt and gets a number; it never
needs to know whether the line is one of the ARM GIC, of the RP1 on a Raspberry Pi 5, or of a
controller that does not exist yet.

```c
struct InterruptRoute route;

/* controller, specifier, cells: the device's interrupt, from devicetree.resource */
if (ResolveInterrupt(controller, specifier, cells, &route) == INTERR_OK &&
    AddInterruptServer(route.ir_Number, route.ir_Flags, &server) == INTERR_OK)
{
    ...
    RemInterruptServer(route.ir_Number, &server);
}
```

## What is built

| File | What it is |
|---|---|
| `interrupt.library` | The core: the list of controllers, the lines, the servers. It knows no hardware. |
| `gic-400.intc` | The driver of the ARM GIC-400 (Pi 4, CM4, Pi 5). It also has the 21 calls of `gic400.library`. |
| `rp1.intc` | The interrupt lines of the RP1, the I/O chip of a Pi 5. |
| `bcm2712-mip.intc` | The MIP of a Pi 5: the block that takes the message interrupts (MSI, MSI-X) of the PCIe slot. |
| `gic400.library` (version 2) | The old name. Every call jumps to the same call of `gic-400.intc`, so drivers built for `gic400.library` keep working. |

All five are for Emu68's ROM: each has a resident tag and no writable data. The build installs
them to `Emu68/interrupt/` of the install tree, for Emu68 to embed; they are not part of the
stack's archive. The library loads a module that the ROM does not have from `LIBS:`, so a new
controller needs no new Emu68.

On a Pi 5 the modules need an Emu68 whose device tree has 68k addresses (`guest-ranges` in its
`/emu68` node). On another they find no registers and register nothing.

## How it works

- **A controller is a module.** A file `<name>.intc` is an Exec library that registers one or
  more controllers with `AddInterruptController()` when it is first opened; a later open tries
  again those it could not register. `ResolveInterrupt()` loads the module for a controller's
  node when nobody has registered that node: it tries each name of the node's `compatible`
  property without the vendor prefix (`arm,gic-400` gives `gic-400.intc`), then the node's own
  name (`rp1` gives `rp1.intc`). A new controller needs a new module and no change to the
  library.
- **Numbers.** Each controller has a range. The GIC's is 0 to its last line, so a GIC line has
  the number it has in `gic400.library` (SPI n is 32 + n). Every other controller gets a range
  from 1024 on when it registers.
- **One server on a line costs nothing.** The controller then calls the driver's server itself.
  For the GIC that is the path `gic400.library` has, plus one branch that is not taken.
- **Several servers on a line** are all called, in the order of their `ln_Pri`, by a routine of
  the library. This is what a shared line needs: the Pi 4's UARTs, the INTx pins of a PCIe slot.
- **Controllers stack.** The RP1's lines arrive at the GIC as PCIe messages. For an edge line
  `rp1.intc` hands the driver's server to the GIC's line as it is, so nothing of the module runs
  when the line rings. For a level line it puts a short routine in between, which calls the
  server and then writes the acknowledge the RP1 waits for. A module on a line of another
  controller resolves that controller before it registers, so that its module is loaded then
  and not while the library is locked for a line's first server.
- **One driver of the GIC.** `gic-400.intc` takes over the whole GIC when it starts, so it does not
  start where another copy of it runs, or a `gic400.library` below version 2, which drives the GIC
  itself.
- **Holding a line back is cheap.** `EnableInterrupt()` and `DisableInterrupt()` take no
  `Disable()`, as each of those is a write on the Amiga's slow bus and some drivers mask their line
  for every interrupt.
- **A server answers like any Exec interrupt server:** Z clear (D0 not 0) when the interrupt was
  its device's. The GIC's module counts the rings that no server claimed. After 1000 of them
  within a second it disables the line and says so in the debug log: otherwise a device that
  nobody cleared would keep the 68k in level 6 for good. `EnableInterrupt()` gives the line
  back. Servers added through `gic400.library`'s `AddIntServerEx()` are not judged, as nothing
  ever required their answer to be right.

`rp1.intc` writes one register for each line, and only through the copies that set or clear
single bits. It never touches the RP1's root port, its MSI-X table, the SoC's MIP block or
another line: Emu68 sets those up and uses three lines itself.

## The API

[`Autodocs/interrupt.doc`](Autodocs/interrupt.doc) describes every call;
[`include/libraries/interrupt.h`](include/libraries/interrupt.h) has the error codes, the flags,
the attributes and what a controller's module implements.

| Offset | Call | For |
|---|---|---|
| -30 | `ResolveInterrupt()` | from a node's interrupt to a number and its trigger |
| -36 | `AddInterruptServer()` | add a server; the first one enables the line |
| -42 | `RemInterruptServer()` | remove it; the last one disables the line |
| -48, -54 | `EnableInterrupt()`, `DisableInterrupt()` | hold a line back for a while |
| -60, -66 | `GetInterruptAttrsA()`, `SetInterruptAttrsA()` | pending, active, priority, CPUs, the storm guard's state |
| -72 | `NextInterruptController()` | list the controllers |
| -78, -84 | `AddInterruptController()`, `RemInterruptController()` | for a controller's module |
| -90, -96 | `AllocInterruptMessages()`, `FreeInterruptMessages()` | message interrupts (MSI, MSI-X), for the driver of a bus |

Open the library with version 2. Version 1 of a library of this name is the PC's (AmigaPorts), which
has other calls at these offsets; its authors move to this one. Version 2.0, which only test builds
of Emu68 carried, had the calls from -198: a driver built for this one does not run on it.

**Message interrupts.** A device raises one by writing a value to an address. A controller that
takes such writes has two more functions, and `AllocInterruptMessages()` hands a request to the
controller a node names, the one a bus's `msi-parent` points at. Each message comes back with
the address, the value and a line's number, which takes servers like any other line. The address
is the one the device writes, on PCI a PCI bus address: the bus's driver puts it into the device
unchanged, and checks first that its bridge passes a write to it on.

`bcm2712-mip.intc` is the first module that takes messages; the PC's APIC will be the next.
`pcie.library` asks it for the devices of a Pi 5's slot and falls back to the bridge's own
messages when the module, or the bridge's window to it, is missing. On a Pi 4 and a CM4 the
bridge takes the messages itself, so nothing changes there.

**The Pi 5 has two MIPs, and the module drives one.** A MIP ("MSI-X Interrupt Peripheral")
turns each message into a GIC line of its own.

| Node | Whose messages | Who drives it |
|---|---|---|
| `mip0`, `msi-controller@1000130000`, which Emu68 marks `reserved` | the RP1's (64) | Emu68, which needs the RP1 before AmigaOS starts: the PiStorm's bus runs on its pins. `rp1.intc` only reads the node, to learn which GIC line each RP1 line arrives on |
| `mip1`, `msi-controller@1000131000`, without a `status`, which counts as `okay` | the slot's (8) | `bcm2712-mip.intc` |

Both nodes have the same `compatible`, and the firmware gives neither a `status`. The mark on
`mip0` is Emu68's: it adds it to the tree when it starts. The module takes only nodes that are
`okay`, so it never touches `mip0`. For `mip1` it sets every message to edge, opens all of them
to the 68k's side and closes them to the VideoCore's, as Linux's `irq-bcm2712-mip.c` does. A
message's line is the GIC's line, and the module hands a server to the GIC as it is: nothing of
the module runs when a message arrives. `AllocInterruptMessages()` for a block returns values
whose first has its low bits clear; as the MIP's values start at the tree's `brcm,msi-offset`
(8), a block of 8 is the whole controller.

**What only one controller can do** is not a call of the library. A module is a library of its
own and may have its own calls, as `gic-400.intc` has the 21 of `gic400.library`. The start of
[`gic/gic_legacy.c`](gic/gic_legacy.c) lists where these differ from `gic400.library` 1.x.

## Why it is built this way

**A board has more than one controller,** and the libraries before this one each serve one:

| Library | Platform | From the tree to its number |
|---|---|---|
| `gic400.library` | Pi 4, CM4, Pi 5 | the caller's work |
| `arm-intc.library` 0.3 (flype44) | Pi 3, Zero 2 | `AIC_GetInterrupt()`, for the `interrupts` property alone |
| `interrupt.library` 1 (AmigaPorts) | PC | `ResolveInterrupt()` |

| Board | Controllers in its tree |
|---|---|
| Pi 3 | the ARM control block, on the cores' local controller; the GPIO controller |
| Pi 4, CM4 | the GIC; on it the GPIO controller and one that collects the HDMI interrupts |
| Pi 5, CM5 | the GIC; on it the RP1 with 64 lines, and on that the RP1's GPIO; seven that collect the lines of the display, HDMI, I2C, the SoC's GPIO controller and others |
| PC | one or more I/O APICs |

- **Modules** keep the library free of hardware: a CM4 never starts the RP1's, and a machine without
  a module gets an error of its own (`INTERR_NO_CONTROLLER`) that a driver can tell from a broken
  tree.
- **Numbers from 1024 up are given at run time,** so a driver must not keep or print them as if they
  meant something. The GIC's are the ones drivers know from `gic400.library`.
- **A call of the library is one every controller could answer.** The rest belongs to a module.
- **`pcie.library` chooses once for a bridge** who takes its messages: the controller the tree
  names, if this library opens, the controller hands out a message and the bridge has a window over
  that message's address. Otherwise the bridge's own slots.

**In Emu68's ROM** all five binaries have the resident priority 126, that of `gic400.library` 1.x,
and stand before the SD drivers in Emu68's list. Emu68 starts its modules by priority, and its SD
driver (priority 20) opens `gic400.library` while it starts: with a forwarder at priority 0 it got
no interrupt, and the card answered only after seconds. The order among the five does not matter. A
second copy in a Kickstart is of no use.

## Building and testing

From the root of the driver stack, with its container wrapper:

```sh
./scripts/docker-build.sh --target emu68-interrupt-library
components/emu68-interrupt-library/tests/run.sh host
```

The tests link the five modules into one program and run it under vamos, over real device trees and
registers of RAM; [`tests/README.md`](tests/README.md) says what they cover and what they cannot
show.

## What is tested and what is missing

Tested on hardware:

- With the driver stack's drivers: the GIC's lines on a CM4 and a Pi 5, the RP1's on a Pi 5.
- A level line of the RP1, with one server and with two, by a test program that uses an SPI
  controller nothing else uses: the line rings again after each acknowledge while its device is
  active, and never without cause.
- `bcm2712-mip.intc` on a Pi 5, from `LIBS:` and from Emu68's ROM: an NVMe drive in the PCIe slot
  gets its MSI-X messages through it, from cold and after warm resets. Holding one of its lines back
  and letting it through takes 0.4 us, and 4 KB reads, one at a time, are as fast as with the
  bridge's own messages.

Not tested: a device with plain MSI in the slot, and so a block of messages.

Missing:

- A controller for the Pi 3 (`brcm,bcm2836-armctrl-ic`). On a Pi 3 every `ResolveInterrupt()`
  answers `INTERR_NO_CONTROLLER`.
- Interrupts between the GIC's CPUs (SGIs), and falling-edge or low-level lines.
- `mip0` for this module. Not planned: Emu68 needs the RP1 from its first instruction on.

## License

MPL-2.0. `gic-400.intc` is built from the sources of
[emu68-gic400-library](https://github.com/rondoval/emu68-gic400-library), under the MPL-2.0
option of its licence. The register facts of the RP1 and the MIP are those of Linux's
`drivers/mfd/rp1.c` and `drivers/irqchip/irq-bcm2712-mip.c`; no code was taken from either.

### Using the SDK from another driver

A driver can build the client headers directly from the SFD, without the rest of the stack. It needs
only `sfdc` in the path.

```cmake
set(INTERRUPT_SDK_ONLY ON)
add_subdirectory("${interrupt_source}" interrupt-sdk)
target_link_libraries(my_driver PRIVATE interrupt)
```

Both builds install `Developer/sfd/interrupt.sfd`. On 68k the same target also
generates `Developer/FD/interrupt_lib.fd`.

For AmigaOS 4, use [sfdc with named interface support](https://github.com/AmigaPorts/sfdc/tree/f81a6a728cae1e18a382a19785303bbe7b1cab00).
In C++ this lets `InterruptIFace::CreateIFace()` request `interrupt` v2.
Older generators request `main` v1, which has a different method table.
With the OS4 toolchain the same target generates `interfaces/interrupt.h`,
`inline4/interrupt.h` and `proto/interrupt.h`. The controller callbacks use the
native PowerPC calling convention. This builds client headers only.
