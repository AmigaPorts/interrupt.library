# SPDX-License-Identifier: MPL-2.0
"""A controller the library has never heard of: the test program registers one of its own (logic/interrupt.c, the
"collector"), for a node of the tree, and the library serves it as it serves the GIC. This is what makes a new
controller a module of its own and no change to the library. Its calls are recorded as "<kind> <line> <value>":
startup and its flags, shutdown, retarget and whether the new target is a server itself (1) or the runner (0)."""
from __future__ import annotations

import pytest

from conftest import (BAD_ARGUMENT, BAD_NUMBER, BUSY, DEVTREE, EDGE, FIRST_FREE_NUMBER, NOT_FOUND, OK, REGISTERED,
                      UNCHECKED, UNSUPPORTED, calls, result)

pytestmark = pytest.mark.logic

TREE = "cm4-guest"
NODE = "alias=gpio"             # an interrupt controller of the tree that has no module
LINES = 8
COLLECT = (NODE, f"collector={LINES},0")
FIRST = FIRST_FREE_NUMBER


def test_a_controller_gets_numbers_behind_every_gics(run):
    steps = run(TREE, *COLLECT, "controllers")
    assert (result(steps[1]), int(steps[1]["first"])) == (OK, FIRST)
    assert steps[2]["controller.0"] == f"collector|gpio@7e200000|{FIRST}|{LINES}"


def test_a_controller_may_ask_for_its_numbers(run):
    steps = run(TREE, NODE, f"collector={LINES},2000", "specifier=3")
    assert (result(steps[1]), int(steps[2]["number"])) == (OK, 2003)


def test_its_node_is_how_drivers_find_it(run):
    """Before it registers the node leads nowhere; after, its own function reads the specifier."""
    steps = run(TREE, NODE, "specifier=3", f"collector={LINES},0", "specifier=3", "specifier=3,1", f"specifier={LINES}")
    assert [result(step) for step in steps[1:]] == [-9, OK, OK, DEVTREE, BAD_NUMBER]
    assert int(steps[3]["number"]) == FIRST + 3


def test_a_node_or_numbers_already_taken_are_refused(run):
    steps = run(TREE, *COLLECT, f"collector={LINES},0", "phandle=1", "specifier=1,9,4", "alias=uart0", "collector=8,316")
    assert result(steps[2]) == REGISTERED, "the same node twice"
    assert result(steps[6]) == REGISTERED, "numbers the GIC has"


def test_a_controller_without_lines_is_refused(run):
    assert result(run(TREE, NODE, "collector=0,0")[1]) == BAD_ARGUMENT


def test_the_first_server_starts_the_line_with_the_server_as_its_target(run):
    steps = run(TREE, *COLLECT, f"add={FIRST + 2},{EDGE},0", "mux=2", f"get={FIRST + 2}")
    assert result(steps[2]) == OK
    assert calls(steps[2]) == [f"startup 2 {EDGE}"]
    assert (steps[3]["claimed"], steps[3]["ran"].split(":")[0]) == ("yes", "0")
    assert (steps[4]["controller"], steps[4]["line"], steps[4]["servers"], steps[4]["enabled"]) == ("collector", "2", "1", "1")


def test_a_second_server_makes_the_runner_the_target_and_the_last_but_one_undoes_it(run):
    steps = run(TREE, *COLLECT, "server=0,0,0", "server=1,-5,0", "server=2,5,1",
                f"add={FIRST},0,0", f"add={FIRST},0,1", f"add={FIRST},0,2", "mux=0",
                f"rem={FIRST},2", f"rem={FIRST},0", "mux=0", f"rem={FIRST},1", "mux=0")
    assert [calls(step) for step in steps[5:8]] == [["startup 0 0"], ["retarget 0 0"], []]
    assert (steps[8]["claimed"], [ran.split(":")[0] for ran in steps[8]["ran"].split()]) == ("yes", ["2", "0", "1"])
    assert [ran.split(":")[1] for ran in steps[8]["ran"].split()] == [str(FIRST)] * 3, "D0 is the line's number"
    assert [calls(step) for step in steps[9:11]] == [[], ["retarget 0 1"]]
    assert (steps[11]["claimed"], steps[11]["ran"].split(":")[0]) == ("no", "1")
    assert calls(steps[12]) == ["shutdown 0 0"]
    assert steps[13]["target"] == "no"


def test_the_runner_says_not_mine_when_no_server_claims(run):
    steps = run(TREE, *COLLECT, "server=0,0,0", "server=1,0,0", f"add={FIRST},0,0", f"add={FIRST},0,1", "mux=0")
    assert (steps[6]["claimed"], len(steps[6]["ran"].split())) == ("no", 2)


def test_an_unchecked_server_that_joins_is_told_to_the_controller(run):
    """A third server is news only if the line's flags change."""
    steps = run(TREE, *COLLECT, f"add={FIRST},0,0", f"add={FIRST},0,1", f"add={FIRST},{UNCHECKED},2", f"get={FIRST}")
    assert calls(steps[4]) == ["retarget 0 0"]
    assert int(steps[5]["flags"]) == UNCHECKED


def test_a_line_the_controller_refuses_has_no_server(run):
    steps = run(TREE, *COLLECT, "collector-refuses", f"add={FIRST},0,0", f"get={FIRST}", f"add={FIRST},0,0", f"get={FIRST}")
    assert (result(steps[3]), steps[4]["servers"]) == (UNSUPPORTED, "0")
    assert (result(steps[5]), steps[6]["servers"]) == (OK, "1")


def test_without_memory_a_server_is_not_added(run):
    steps = run(TREE, *COLLECT, "fail=1", f"add={FIRST},0,0", f"get={FIRST}")
    assert (result(steps[3]), calls(steps[3]), steps[4]["servers"]) == (-7, [], "0")


def test_enable_and_disable_are_the_controllers(run):
    steps = run(TREE, *COLLECT, f"add={FIRST},0,0", f"disable={FIRST}", f"get={FIRST}", f"set={FIRST},priority,1")
    assert (result(steps[3]), steps[4]["enabled"]) == (OK, "0")
    assert "priority" not in steps[4] and steps[5]["changed"] == "0"


def test_a_controller_with_servers_cannot_leave(run):
    steps = run(TREE, *COLLECT, f"add={FIRST},0,0", "uncollect", f"rem={FIRST},0", "uncollect", "uncollect",
                "specifier=3", f"add={FIRST},0,0")
    assert [result(step) for step in steps[3:]] == [BUSY, OK, OK, NOT_FOUND, -9, BAD_NUMBER]
