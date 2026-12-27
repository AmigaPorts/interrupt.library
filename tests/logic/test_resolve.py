# SPDX-License-Identifier: MPL-2.0
"""From a device's interrupt in the tree to a number a driver adds its server to: ResolveInterrupt() on the boards'
trees, with the controller's module loaded at the first question. The devices and what is expected of them are
emu68-common's (devices.py)."""
from __future__ import annotations

import pytest

from emu68test.devices import DEVICES

from conftest import (BAD_ARGUMENT, BAD_NUMBER, DEVTREE, EDGE, FIRST_FREE_NUMBER, NO_CONTROLLER, OK, RP1_INTC_BLOCK,
                      RP1_LINES, result)

pytestmark = pytest.mark.logic

GIC_TREES = ("cm4", "cm4-guest", "pi5-guest")
RP1_TYPE_EDGE, RP1_TYPE_LEVEL = 1, 4
RP1_USB0 = "open=/axi/pcie@1000120000/rp1/usb@200000"
SECOND_RP1 = "/axi/pcie@1000140000/rp1"


def at_gic(tree: str):
    """Each device of a tree with interrupts at the GIC."""
    return [pytest.param(tree, unit, id=f"{tree}-{unit.name}") for unit in DEVICES[tree]
            if any(number is not None for number in unit.irq)]


def at_rp1(tree: str):
    """Each device of a tree with interrupts at the RP1."""
    return [pytest.param(tree, unit, id=f"{tree}-{unit.name}") for unit in DEVICES[tree]
            if unit.lines and unit.lines[0].controller == "rp1"]


@pytest.mark.parametrize("tree, unit", [case for tree in GIC_TREES for case in at_gic(tree)])
def test_an_interrupt_at_the_gic_has_the_gics_number(run, tree, unit):
    """SPI + 32, PPI + 16: the numbers gic400.library has, so a driver that moves over keeps its lines."""
    steps = run(tree, unit.find, *(f"resolve={index}" for index in range(len(unit.irq))))[1:]
    assert [(step["found"], result(step), int(step["number"])) for step in steps] == \
        [("yes", OK, number) for number in unit.irq]


@pytest.mark.parametrize("tree, unit", [case for tree in GIC_TREES for case in at_gic(tree) if case.values[1].lines])
def test_the_trigger_is_the_one_the_tree_states(run, tree, unit):
    steps = run(tree, unit.find, *(f"resolve={index}" for index in range(len(unit.lines))))[1:]
    assert [int(step["flags"]) for step in steps] == [EDGE if line.specifier[2] == 1 else 0 for line in unit.lines]


@pytest.mark.parametrize("tree, unit", at_rp1("pi5-guest"))
def test_an_interrupt_at_the_rp1_is_a_line_of_the_rp1(run, tree, unit):
    """Its numbers come behind every GIC's; the trigger is the second cell."""
    steps = run(tree, unit.find, *(f"resolve={index}" for index in range(len(unit.lines))))[1:]
    assert [(step["controller"], result(step), int(step["number"]), int(step["flags"])) for step in steps] == \
        [("rp1", OK, FIRST_FREE_NUMBER + line.specifier[0], EDGE if line.specifier[1] == RP1_TYPE_EDGE else 0)
         for line in unit.lines]


@pytest.mark.parametrize("tree, unit", [*at_gic("pi5"), *at_rp1("pi5")])
def test_todays_pi5_tree_leads_to_no_registers_so_nobody_takes_its_interrupts(run, tree, unit):
    """Neither module starts on a tree without 68k addresses: the beta's own gic400.library stays in charge."""
    steps = run(tree, unit.find, "resolve=0", "map")
    assert (steps[1]["found"], result(steps[1])) == ("yes", NO_CONTROLLER)
    assert int(steps[2]["rp1s"]) == 0


@pytest.mark.parametrize("unit", [unit for unit in DEVICES["pi3"] if unit.lines],
                         ids=lambda unit: unit.name)
def test_a_controller_without_a_module_is_no_controller(run, unit):
    """A Pi 3's: its node names no module this program has."""
    assert result(run("pi3", unit.find, "resolve=0")[1]) == NO_CONTROLLER


def test_a_gpio_block_that_is_a_controller_too_has_no_module(run):
    assert result(run("cm4-guest", "alias=gpio", "specifier=4,1")[1]) == NO_CONTROLLER


@pytest.mark.parametrize("tree, node, specifier, error", [
    ("cm4-guest", "phandle=1", "0,176", DEVTREE),                   # two cells
    ("cm4-guest", "phandle=1", "2,176,4", DEVTREE),                 # neither SPI nor PPI
    ("cm4-guest", "phandle=1", "0,176,0", DEVTREE),                 # no trigger
    ("cm4-guest", "phandle=1", "0,1000,4", BAD_NUMBER),             # more than the GIC has
    ("pi5-guest", "open=/axi/pcie@1000120000/rp1", "31,1,0", DEVTREE),
    ("pi5-guest", "open=/axi/pcie@1000120000/rp1", "31,0", DEVTREE),
    ("pi5-guest", "open=/axi/pcie@1000120000/rp1", f"{RP1_LINES},1", BAD_NUMBER),
])
def test_a_specifier_that_is_not_the_controllers_is_refused(run, tree, node, specifier, error):
    step = run(tree, node, f"specifier={specifier}")[1]
    assert result(step) == error
    assert (step["number"], step["flags"]) == ("1515870810", "1515870810"), "the route was written"


def test_no_node_is_a_bad_argument(run):
    assert result(run("cm4-guest", "open=/no/such/node", "specifier=0,176,4")[1]) == BAD_ARGUMENT


@pytest.mark.parametrize("tree", ["cm4", "cm4-guest", "pi5-guest"])
def test_the_gics_registers_are_where_the_tree_has_them(run, tree):
    gic = next(unit for unit in DEVICES[tree] if unit.name == "gic")
    step = run(tree, "phandle=1", "specifier=1,9,4", "map")[2]
    assert (int(step["distributor"], 16), int(step["cpu_interface"], 16)) == gic.reg


def test_the_rp1s_interrupt_block_is_found_through_its_ranges(run):
    """It has no node: it is at 0x108000 of the RP1's peripherals, the first of which is where "ranges" starts."""
    usb = next(unit for unit in DEVICES["pi5-guest"] if unit.name == "rp1-xhci0")
    step = run("pi5-guest", RP1_USB0, "resolve=0", "map")[2]
    assert int(step["rp1s"]) == 1
    assert int(step["rp1.0"], 16) == usb.reg[0] - 0x200000 + RP1_INTC_BLOCK


def test_the_controllers_are_listed_with_their_numbers(run):
    """The GIC is not among them yet: its module starts when the RP1 first needs a line of it."""
    step = run("pi5-guest", RP1_USB0, "resolve=0", "controllers")[2]
    assert [step[f"controller.{index}"] for index in range(int(step["controllers"]))] == [
        "ARM GIC-400|interrupt-controller@7fff9000|0|320", "RP1|rp1|1024|64"]   # the RP1 brings the GIC it hangs on


def test_a_module_starts_only_when_its_controller_is_asked_for(run):
    """On a CM4 nobody asks for an RP1; on a Pi 5 the GIC comes with the RP1, which needs it."""
    assert run("cm4-guest", "controllers")[0]["controllers"] == "0"
    step = run("cm4-guest", "phandle=1", "specifier=0,176,4", "controllers")[2]
    assert (step["controllers"], step["controller.0"].split("|")[0]) == ("1", "ARM GIC-400")


def test_two_rp1s_are_two_controllers(run):
    """Each with its registers and its numbers."""
    steps = run("two-rp1", RP1_USB0, "resolve=0", f"open={SECOND_RP1}/usb@200000", "resolve=0", "map", "controllers")
    first, second, addresses = int(steps[1]["number"]), int(steps[3]["number"]), steps[4]
    assert (result(steps[1]), result(steps[3])) == (OK, OK)
    assert {first - 31, second - 31} == {FIRST_FREE_NUMBER, FIRST_FREE_NUMBER + RP1_LINES}
    assert {int(addresses[f"rp1.{index}"], 16) for index in range(int(addresses["rp1s"]))} == {0xF3108000, 0xF8108000}
    assert steps[5]["controllers"] == "3"   # and the GIC, which the first RP1 brought

