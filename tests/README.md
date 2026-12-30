# interrupt.library test suite

Host tests: the five modules, built as they are for the Amiga, linked into one m68k program and
run under vamos. They start through their resident tags, read real device trees, and write
registers that are RAM. No Amiga is needed.

```sh
tests/run.sh host                 # everything, half a minute
tests/run.sh host -k storm        # pytest options go through
```

The suite builds on the stack's common test harness (emu68-common's `testing/README.md`), which
it takes from the stack's install tree, so build this component first, from the root of the
stack: `scripts/docker-build.sh --target emu68-interrupt-library`. It also needs vamos and `dtc`.
For a build in other folders set `EMU68_TESTING` to `<install dir>/share/emu68-testing` and
give `--build-dir=` and `--install-dir=`.

| Part | What it covers |
|---|---|
| `logic/test_resolve.py` | `ResolveInterrupt()` for every device of emu68-common's `devices.py` on `cm4-guest`, `pi5-guest` and `pi3`, and the refusal on `cm4` and `pi5`, the trees of an older Emu68; specifiers that are refused; where the modules look for their registers; two RP1s; modules loaded only when asked for |
| `logic/test_pi3.py` | a Pi 3, which has no GIC and no RP1, on `pi3` and `pi3-guest`: `gic-400.intc` and `gic400.library` do not open, take no register address, hook into no interrupt and give their memory back; `interrupt.library` and `rp1.intc` open and change nothing |
| `logic/test_gic.py` | a GIC line with one server and with several; the dispatcher's pass over lines that ring; the attributes; the storm guard; what keeps the module from starting, a second copy of itself included |
| `logic/test_rp1.py` | every write to an RP1 line's register, in order, for edge and level lines, on a line as Emu68 leaves it and on an untouched one; who is called at the GIC; the acknowledge; a second RP1; lines whose messages nobody takes; an RP1 that could not be registered, at the module's next open |
| `logic/test_mip.py` | the Pi 5's MIP on `pi5-guest`: the registers it writes at its start; a message's address and value; 8 messages, all or none; blocks, placed by their values; who is called at the GIC, and on which line; enable, disable and shutdown; a line that was not set aside; the RP1's MIP, which gets no controller; a MIP that could not be registered, at the module's next open; the registers set up before the controller is registered; a bus without `#size-cells` |
| `logic/test_legacy.py` | a driver built for `gic400.library`: the forwarder's 21 vectors, and each call's effect at the GIC |
| `logic/test_controller.py` | a controller the library has never heard of, registered by the test program: numbers, its own specifier, start, retarget, shutdown, errors, removal |
| `logic/test_messages.py` | message interrupts, with the test program's controller as the one that takes them: single messages and blocks, the numbers, servers on a message's line, too many, requests that make no sense, a controller without messages, freeing, a controller that answers a line it does not have |
| `gates/` | kernel-doc and complexity over all of the component's C; no peripheral address in the source; the offsets and registers of the calls in the generated FD file |
| `trees/two-rp1.dts` | made up: emu68-common's `pi5-guest` with a second RP1 |
| `trees/mip-default-cells.dts` | made up: `pi5-guest` with a MIP on a bus that has no `#size-cells` |

## How the program works

`logic/interrupt.c` is the driver: its header comment lists the steps a test can give it.
Under it:

- **`loader.c`** does what exec does for a resident tag: it builds a module's base and jump
  table from `rt_Init` and calls the module's own `LibInit` and `LibOpen`. `OpenLibrary()` in
  the fake exec leads there, so the modules load each other as on an Amiga. It also counts
  the calls of `Disable()` in each step: on an Amiga each is a write on its bus, and the way of
  `EnableInterrupt()` and `DisableInterrupt()` is to take none.
- **`registers.h` and `model.c`.** Each address a module takes from the tree becomes the address
  of a page of RAM, and the tree's answer is kept for the test. Writes go through the model,
  which knows the registers where a 1 sets or clears a bit, and records every write to an RP1.
  The assembly routines read and write the pages directly.
- **`legacy.c`** calls through emu68-gic400-library's own headers, as an old driver does.
- **A line rings** when the test fills the GIC's acknowledge register and calls the server the
  GIC's module gave to `AddIntServer(INTB_EXTER)`, as Exec would.

## What these tests cannot show

- That the registers behave as the model says: an RP1 that sends again after the acknowledge,
  a GIC that samples a level line after the end of interrupt. That takes a Pi 5 and a CM4.
- That a message of the Pi 5's MIP arrives: that the PCIe bridge passes the device's write on,
  and that the MIP rings the GIC line the tree's `msi-ranges` and `brcm,msi-offset` give. The
  model's MIP is plain RAM.
- Timing and latency.
- Anything with two tasks or a real interrupt at the wrong moment: the program has one thread.
- The modules as files: here they are linked into one program, not loaded by exec. The build
  checks their layout (entry, resident tag, no writable data) and the Z flag of the three
  interrupt routines.
