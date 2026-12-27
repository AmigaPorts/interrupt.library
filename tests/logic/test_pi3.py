# SPDX-License-Identifier: MPL-2.0
"""The modules on a Pi 3, which has neither a GIC nor an RP1. Emu68 has one kernel for the Pi 3 and the Pi 4 and
embeds all four modules in it, so they start there too: the GIC's must stay out of the way, the others do no harm.
A driver tells the boards apart by whether gic400.library opens."""
from __future__ import annotations

import pytest

from emu68test.devices import DEVICES

from conftest import NO_CONTROLLER, result

pytestmark = pytest.mark.logic

GIC_MODULE, OLD_NAME, RP1_MODULE = "library=gic-400.intc", "library=gic400.library", "library=rp1.intc"
NOTHING_MAPPED = {"distributor": 0, "cpu_interface": 0, "rp1s": 0}


@pytest.fixture(params=("pi3", "pi3-guest"))
def tree(request) -> str:
    """The Pi 3's tree as Emu68 has it today, and with 68k addresses ("guest-ranges")."""
    return request.param


def mapped(step: dict[str, str]) -> dict[str, int]:
    """The register addresses the modules asked the tree for: without one, a module can touch no register."""
    return {name: int(step[name], 0) for name in NOTHING_MAPPED}


def test_neither_the_gics_module_nor_the_old_library_opens(run, tree):
    """At a second try too."""
    steps = run(tree, GIC_MODULE, OLD_NAME, GIC_MODULE, OLD_NAME)
    assert [step["opened"] for step in steps] == ["no"] * 4


def test_the_gics_module_touches_no_register_and_no_interrupt(run, tree):
    steps = run(tree, GIC_MODULE, OLD_NAME, "map", "held", "controllers")
    assert mapped(steps[2]) == NOTHING_MAPPED
    assert (steps[3]["level6"], steps[4]["controllers"]) == ("no", "0")


def test_the_gics_module_gives_its_memory_back(run, tree):
    steps = run(tree, "held", GIC_MODULE, "held")
    assert int(steps[0]["bytes"]) > 0, "the library's own base is counted"
    assert steps[2]["bytes"] == steps[0]["bytes"]


def test_the_library_and_the_rp1s_module_open_and_change_nothing(run, tree):
    """The run fixture has opened interrupt.library."""
    steps = run(tree, RP1_MODULE, "controllers", "map", "held")
    assert (steps[0]["opened"], steps[1]["controllers"]) == ("yes", "0")
    assert mapped(steps[2]) == NOTHING_MAPPED
    assert steps[3]["level6"] == "no"


def test_a_devices_interrupt_has_no_controller_with_every_module_started(run, tree):
    """A driver then polls, or goes to arm-intc.library."""
    units = [unit for unit in DEVICES[tree] if unit.lines]
    steps = run(tree, RP1_MODULE, GIC_MODULE, OLD_NAME, *(step for unit in units for step in (unit.find, "resolve=0")))
    assert units and [result(step) for step in steps[4::2]] == [NO_CONTROLLER] * len(units)
