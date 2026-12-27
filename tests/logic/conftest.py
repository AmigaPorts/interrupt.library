# SPDX-License-Identifier: MPL-2.0
"""What the logic tests share: the device trees, LogicInterrupt's runs, and the numbers of the public header."""
from __future__ import annotations

from pathlib import Path

import pytest

OWN = Path(__file__).resolve().parents[1] / "trees"
BOARDS = ("cm4", "cm4-guest", "pi5", "pi5-guest", "pi3", "pi3-guest")

# libraries/interrupt.h
OK, BAD_NUMBER, BAD_ARGUMENT, REGISTERED, NOT_FOUND = 0, -2, -3, -5, -6
NO_MEMORY, DEVTREE, NO_CONTROLLER, UNSUPPORTED, TRIGGER, BUSY, NO_MESSAGES = -7, -8, -9, -10, -11, -12, -13
EDGE, ACTIVE_LOW, UNCHECKED = 1, 2, 4
BLOCK = 1                       # INTMF_BLOCK
MESSAGE_BLOCK_MAX = 32
FIRST_FREE_NUMBER = 1024
STORM_LIMIT, STORM_WINDOW_US = 1000, 1_000_000

# gic-400.intc
GUARD_ON, GUARD_STORMED = 0x01, 0x80
DEFAULT_PRIORITY = 0x80
NO_LINE = 1023

# An RP1 line's register
RP1_ENABLE, RP1_ACK, RP1_ACK_ENABLE = 0x1, 0x4, 0x8
RP1_LINES = 64
RP1_INTC_BLOCK = 0x108000


@pytest.fixture(scope="session")
def blobs(tree_blobs) -> Path:
    """The folder with every tree compiled."""
    return tree_blobs(*BOARDS, *(path.stem for path in sorted(OWN.glob("*.dts"))), own=OWN)


@pytest.fixture
def run(logic_program, blobs):
    """LogicInterrupt's steps after tree=<tree> and library=interrupt.library, and their results: one dict a step,
    the two first steps left out. A step that leaves Forbid(), Disable() or a semaphore held fails the test."""
    def steps(tree: str, *given: str, library: bool = True) -> list[dict[str, str]]:
        first = [f"tree=TREES:{tree}.dtb"] + (["library=interrupt.library"] if library else [])
        found = logic_program("LogicInterrupt").run(*first, *given, volumes={"TREES": blobs}).steps()
        assert len(found) == len(first) + len(given)
        for index, step in enumerate(found):
            assert step["balanced"] == "yes", f"step {index} leaves Forbid(), Disable() or a semaphore held"
        if library:
            assert found[1]["opened"] == "yes"
        return found[len(first):]
    return steps


def calls(step: dict[str, str]) -> list[str]:
    """The writes to the RP1s' registers and the calls of the program's own controller during a step, in order:
    "<kind> <value>" each."""
    return [f"{step[f'call.{index}.kind']} {step[f'call.{index}.value']}" for index in range(int(step["calls"]))]


def result(step: dict[str, str]) -> int:
    """A step's INTERR_ code."""
    return int(step["result"])
