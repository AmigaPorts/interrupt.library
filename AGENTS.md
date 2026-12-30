# emu68-interrupt-library

`interrupt.library`: one API for Exec interrupt servers on any interrupt controller of a board under
Emu68, with a module for each controller and a `gic400.library` that forwards to the GIC's module.

- `README.md`: how it works, what is tested on hardware and what is missing. Keep that list true.
- `Autodocs/interrupt.doc`: the API reference, hand-written in the NDK layout (form feeds, 77-column
  headers, LF). A change to what a call does goes into its entry and into `VERSIONS`.
- `include/libraries/interrupt.h`: what a controller has to implement.
- `tests/README.md`: what the suite covers and what it cannot show.

## Build and test

From the root of `emu68-driver-stack`, never host `cmake`:

```sh
./scripts/docker-build.sh --target emu68-interrupt-library
components/emu68-interrupt-library/tests/run.sh host
```

- After a change to C: zero errors, zero warnings and the host tests, which include the code gates.
- The suite refuses binaries older than the source: build again after any change, a comment included.
- The binaries are for Emu68's ROM. A module the ROM has is never loaded from `LIBS:`, so testing a
  new build of one on an Amiga takes a new Emu68.

## Layout

| Path | What |
|---|---|
| `sfd/`, `include/` | the public API; the other headers and the FD file are generated |
| `library/` | `interrupt.library`, the core |
| `gic/`, `rp1/`, `mip/` | the controllers' modules: the ARM GIC-400, and the RP1 and MIP of a Pi 5. The controller file of each says what it reads from the device tree |
| `forwarder/` | `gic400.library` |

## Rules

**API**

- **The ABI is fixed:** the offsets and registers of the calls, the error and tag values, and the
  layout of the public structures; for `gic-400.intc` and the forwarder, the offsets of
  `gic400.library`. New calls go at the end of the SFD, new functions of a controller at the end of
  the ops, where a module without them leaves NULL.
- **A call is one every controller could answer.** What only one controller can do is a call of that
  controller's module, which is a library of its own.
- **The core knows no hardware and no controller's name.**

**Code**

- **ROM-able:** no writable `.data` or `.bss`; state lives in the base or in allocated memory.
- **The interrupt path is assembly:** file-scope `asm()` in files kept out of LTO. With one server on
  a GIC line it is the path of `gic400.library` plus one branch not taken: do not add to it. What a
  claimed interrupt does not need goes behind the `beq` to the slow path.
- **`EnableInterrupt()` and `DisableInterrupt()` take no `Disable()`,** through any controller: each is
  a slow write on the Amiga's bus, and a driver may do both for every interrupt.
- **The core never links a server's `struct Interrupt`,** but a record of its own, so a driver may give
  one structure to several lines, and a module may pass a driver's server to the controller above.
- No CPU flags here: they come from the stack's toolchain file. The code must run on a 68020.

**Modules**

- **A module registers its controllers in `LibOpen`, not in `LibInit`,** and each open tries again
  those not registered yet. The core does not hold its semaphore while it opens a module.
- **A controller is ready before it is registered:** its hardware is set up and the module of the
  controller above it is loaded. From then on another task can use it, and a line starts with the
  core's semaphore held, when no module can be loaded.
- **Nobody expunges:** the GIC calls into the modules, and the core keeps their controllers.

**Hardware**

- **The GIC is shared with Emu68.** Never clear the distributor's enable bit. `gic-400.intc` refuses to
  start beside another driver of the GIC (a second copy, or a `gic400.library` 1.x): keep that check
  ahead of any access to the hardware.
- **The RP1 is shared with Emu68 too.** Write a line's register only through its set and clear copies;
  never the root port, the MSI-X table, MIP or another line.
- **The device tree only through public calls:** `devicetree.resource` for nodes, addresses and
  interrupts, emu68-common's `devtree.h` also for single properties. No legacy mode for older trees:
  the modules are part of the Emu68 whose tree they read.

**Sources**

- Every file is MPL-2.0, tests included. Copy no code from the stack's GPL components.
- Linux is a source of facts, not of code.
- Never edit devicetree.resource or mailbox.resource.
