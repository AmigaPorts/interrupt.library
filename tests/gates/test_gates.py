# SPDX-License-Identifier: MPL-2.0
"""emu68-common's code gates (emu68test/gates.py) on all of the component's C, its check for addresses in the
source, and the offsets of the library's calls in the FD file the build made."""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

import pytest

from emu68test.gates import Gates

pytestmark = pytest.mark.gates

COMPONENT = Path(__file__).resolve().parents[2]
CHECK = COMPONENT.parent / "emu68-common" / "scripts" / "address-literal-check.py"
SOURCES = sorted(path for folder in ("library", "gic", "rp1", "mip", "forwarder", "tests/logic")
                 for path in (COMPONENT / folder).glob("*.c"))
GATES = Gates(root=COMPONENT, sources=SOURCES, allow_list=COMPONENT / "tests" / "complexity-allow.txt")

# The calls of version 2 and their offsets: an ABI, so the test states them and does not derive them.
CALLS = {
    "ResolveInterrupt": -30, "AddInterruptServer": -36, "RemInterruptServer": -42, "EnableInterrupt": -48,
    "DisableInterrupt": -54, "GetInterruptAttrsA": -60, "SetInterruptAttrsA": -66,
    "NextInterruptController": -72, "AddInterruptController": -78, "RemInterruptController": -84,
    "AllocInterruptMessages": -90, "FreeInterruptMessages": -96,
}
REGISTERS = {
    "ResolveInterrupt": "a0,a1,d0,a2", "AddInterruptServer": "d0,d1,a1", "RemInterruptServer": "d0,a1",
    "EnableInterrupt": "d0", "DisableInterrupt": "d0", "GetInterruptAttrsA": "d0,a0", "SetInterruptAttrsA": "d0,a0",
    "NextInterruptController": "a0", "AddInterruptController": "a0", "RemInterruptController": "a0",
    "AllocInterruptMessages": "a0,d0,d1,a1", "FreeInterruptMessages": "a0,d0",
}
OFFSET_STEP = 6


def test_every_function_has_its_kernel_doc():
    assert GATES.kerneldoc_findings() == []


def test_every_function_stays_within_the_complexity_limit():
    assert GATES.complexity_findings() == []


def test_no_peripheral_address_is_written_into_the_source():
    done = subprocess.run([sys.executable, "-I", str(CHECK), str(COMPONENT)], capture_output=True, text=True)
    assert done.returncode == 0, done.stdout + done.stderr


def test_the_calls_are_at_their_offsets_with_their_registers(request):
    """From the FD file, which is what a program in another language is built against."""
    fd = Path(request.config.getoption("--install-dir")) / "Developer" / "FD" / "interrupt_lib.fd"
    offset, found, registers = None, {}, {}
    for line in fd.read_text().splitlines():
        if line.startswith("##bias"):
            offset = -int(line.split()[1])
        elif line and line[0].isalpha():
            name = line.split("(")[0]
            found[name], registers[name] = offset, line.rsplit("(", 1)[1].rstrip(")").lower()
            offset -= OFFSET_STEP
    assert found == CALLS
    assert registers == REGISTERS
