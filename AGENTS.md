# emu68-interrupt-library

## Role

- `interrupt.library` version 2: one API for Exec interrupt servers on any interrupt controller
  of a board under Emu68. With it: `gic-400.intc` (the GIC's driver), `rp1.intc` (the RP1 of a
  Pi 5), `bcm2712-mip.intc` (the Pi 5's MIP, which takes the PCIe slot's message interrupts) and
  `gic400.library` version 2, a forwarder to `gic-400.intc`.
- `README.md` says how it works. What a module reads from the device tree is at the start of its
  controller file (`rp1/rp1_controller.c`, `mip/mip_controller.c`), what a controller has to
  implement in `include/libraries/interrupt.h`.
- Licence: `MPL-2.0`, every file, tests included. Do not copy code from a GPL component of the
  stack into it (the forwarder of `emu68-pcie-library/compat` is GPL-2.0).
- State: version 2.1, in no release, and nothing of it is in the stack's archive. Emu68
  is to embed all five files. `README.md` lists what is tested on hardware; keep that list true.

## Build and test

From the root of `emu68-driver-stack`, never host `cmake`:

```sh
./scripts/docker-build.sh --target emu68-interrupt-library
components/emu68-interrupt-library/tests/run.sh host
```

- It needs `emu68-common` and, for its test program alone, the headers of
  `emu68-gic400-library`.
- The binaries are installed to `<install>/Emu68/interrupt/`, for Emu68 to embed, and not to
  `LIBS`: the forwarder has the name of the old library. A module the ROM has is never loaded
  from `LIBS:`, so testing a new build of one takes a new Emu68.
- After a change to C: zero errors and zero warnings, and the host tests, which include the
  gates (kernel-doc on every function, a complexity of at most 10, no peripheral address in the
  source, the offsets of the FD file).
- The suite refuses binaries older than the source: build again after any change, a comment
  included.

## Layout

| Path | What |
|---|---|
| `sfd/interrupt.sfd`, `include/libraries/interrupt.h` | the public API; the headers and the FD file are generated |
| `library/` | the core: `controllers.c`, `servers.c`, `attrs.c`, `resolve.c` (loads modules), `messages.c` (message interrupts), `chain.c` (the runner of a line with several servers, assembly) |
| `gic/` | `gic-400.intc`: `gic_main.c` (the module, what keeps it from starting), `gic_controller.c` (the tree, the start, the controller's functions), `gic_dispatch.c` (the server on `INTB_EXTER`, assembly, and the storm guard), `gic_legacy.c` (gic400.library's 21 calls), `gic_hw.c` |
| `rp1/` | `rp1.intc`: `rp1_main.c` (the module), `rp1_controller.c`, `rp1_glue.c` (the acknowledge of a level line, assembly) |
| `mip/` | `bcm2712-mip.intc`: `mip_main.c` (the module), `mip_controller.c` (messages only; a message's line is a GIC line, and the server goes to the GIC as it is) |
| `forwarder/` | `gic400.library` version 2 |
| `tests/` | the suite; `tests/README.md` |
| `Autodocs/interrupt.doc` | the API reference, hand-written in the NDK layout (form feeds, 77-column headers, LF) |

## Rules

- **The ABI is fixed where it is stated:** the offsets from -30 (the gate tests them), the
  registers, the error values, the tag values, the layout of `struct InterruptController`,
  `struct InterruptControllerOps` and `struct InterruptMessage`, and the 21 offsets of
  `gic-400.intc` and the forwarder. New calls go at the end of the SFD, new functions of a
  controller at the end of the ops, where a module without them leaves NULL.
- **A call is one every controller could answer.** What only one controller can do is a call of
  that controller's module, which is a library of its own.
- **A change to what a call does** goes into its Autodoc entry and into `VERSIONS` there.
- **ROM-able:** no writable `.data` or `.bss`; state lives in the base or in allocated memory.
  `emu68_module_layout()` checks it at link time.
- **The interrupt path is assembly, and counted.** `gic_dispatch`, `chain_run` and
  `rp1_level_run` are file-scope `asm()` in translation units kept out of LTO, in sections
  `.text.isr.<name>`, and the build checks their Z flag. With one server on a GIC line the path
  is that of `gic400.library` plus one branch not taken: do not add to it. What a claimed
  interrupt does not need goes behind the `beq` to the slow path.
- **`EnableInterrupt()` and `DisableInterrupt()` take no `Disable()`,** through any controller: each
  is a write on the Amiga's bus, and a driver may do both for every interrupt. Seven pairs on that
  way made an NVMe drive's 4 KB reads 14% slower. A test counts them.
- **The core knows no hardware and no controller's name.** What is special about a controller
  is in its module.
- **The core never links a server's `struct Interrupt`.** It keeps a record of its own for each
  server (`struct InterruptServer`), so a driver may give one structure to several lines and a
  module may hand a driver's server to the controller above.
- **A module registers its controllers in `LibOpen`, not in `LibInit`,** and each open tries again
  those that are not registered yet. The core does not hold its semaphore while it calls
  `OpenLibrary()` for a module.
- **A controller is ready before it is registered:** its hardware is set up, and the module of the
  controller above it is loaded (it resolves one of its lines there). From the registration on
  another task can use it, and a line starts with the core's semaphore held, when no module can be
  loaded.
- **Nobody expunges:** the GIC calls into the modules, and `interrupt.library` keeps their
  controllers.
- **The GIC is shared with Emu68.** Never clear the distributor's enable bit. `gic-400.intc`
  refuses to start while another copy of it, or a `gic400.library` below version 2, is in exec's
  list: each driver takes the whole GIC. Keep that check ahead of any access to the hardware.
- **The RP1 is shared with Emu68 too.** Write a line's register only through its set and clear
  copies; never the root port, the MSI-X table, MIP or another line. The tests fail on a write
  to a whole register.
- **Device tree only through public calls:** nodes, addresses and interrupts from
  `devicetree.resource` 2.0 (`resources/devicetree.h`), as each module is part of the Emu68 whose
  tree it reads and needs no legacy mode; single properties also with emu68-common's `devtree.h`.
  Never edit devicetree.resource or mailbox.resource.
- **Linux is a source of facts, not of code** (`drivers/mfd/rp1.c`, `irq-bcm2712-mip.c`).
- 68020 and up: no CPU flags here, they come from the stack's toolchain file.
