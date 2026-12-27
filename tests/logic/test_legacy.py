# SPDX-License-Identifier: MPL-2.0
"""A driver built for gic400.library: it opens that name, gets the forwarder, and each of its 21 calls arrives at
gic-400.intc. Called through emu68-gic400-library's own headers (logic/legacy.c)."""
from __future__ import annotations

import pytest

from conftest import BAD_ARGUMENT, BAD_NUMBER, NOT_FOUND, OK, result

pytestmark = pytest.mark.logic

TREE = "cm4-guest"
OPEN = "library=gic400.library"
XHCI = 208
ALREADY_REGISTERED, NOT_ROUTABLE = -5, -4      # libraries/gic400.h
LINES = 320                                    # what the model's GIC says it has


def old(call: str, first: int = 0, second: int = 0, server: int = 0) -> str:
    """The step for one call."""
    return f"old={call},{first},{second},{server}"


def test_the_old_name_opens_as_version_2_and_starts_the_gics_module(run):
    steps = run(TREE, OPEN, "controllers")
    assert (steps[0]["opened"], steps[0]["version"]) == ("yes", "2")
    assert (steps[1]["controllers"], steps[1]["controller.0"].split("|")[0]) == ("1", "ARM GIC-400")


def test_the_old_name_opens_without_the_driver_opening_interrupt_library_itself(run):
    steps = run(TREE, OPEN, old("EnableInt", XHCI), library=False)
    assert (steps[0]["opened"], result(steps[1])) == ("yes", OK)


def test_each_of_the_21_vectors_jumps_to_the_same_offset_of_the_gics_module(run):
    step = run(TREE, OPEN, "stubs")[1]
    assert (step["forward"], step["detail"]) == ("yes", "")


def test_a_server_added_the_old_way_is_served_and_its_line_is_not_guarded(run):
    """An old server may answer anything: the storm guard must not judge it."""
    steps = run(TREE, OPEN, "server=0,0,0", old("AddIntServerEx", XHCI, 1), f"line={XHCI}", f"ring={XHCI}",
                f"storm={XHCI},1500", old("RemIntServerEx", XHCI), f"line={XHCI}", old("RemIntServerEx", XHCI))
    assert result(steps[2]) == OK
    assert (steps[3]["enabled"], steps[3]["edge"], steps[3]["target"], int(steps[3]["guard"])) == ("yes", "yes", "server0", 0)
    assert int(steps[3]["priority"]) == 0, "the priority the driver gave"
    assert steps[4]["ran"] == f"0:{XHCI}"
    assert int(steps[5]["rings"]) == 1500
    assert (result(steps[6]), steps[7]["enabled"], steps[7]["target"], result(steps[8])) == (OK, "no", "none", NOT_FOUND)


def test_a_second_old_server_on_a_line_now_shares_it(run):
    """Version 1 refused it; another trigger than the line's is still refused, with the code version 1 had."""
    steps = run(TREE, OPEN, old("AddIntServerEx", XHCI, 0, 0), old("AddIntServerEx", XHCI, 0, 1),
                old("AddIntServerEx", XHCI, 1, 2), f"ring={XHCI}")
    assert [result(step) for step in steps[1:4]] == [OK, OK, ALREADY_REGISTERED]
    assert steps[4]["ran"] == f"0:{XHCI} 1:{XHCI}"


@pytest.mark.parametrize("before, call, answer, detail", [
    ([], old("GetIntStatus", XHCI), OK, "0 0 0"),
    ([old("EnableInt", XHCI), old("SetIntPending", XHCI)], old("GetIntStatus", XHCI), OK, "1 0 1"),
    ([old("EnableInt", XHCI), old("DisableInt", XHCI), old("SetIntActive", XHCI)], old("GetIntStatus", XHCI), OK, "0 1 0"),
    ([old("SetIntPending", XHCI), old("ClearIntPending", XHCI), old("SetIntActive", XHCI), old("ClearIntActive", XHCI)],
     old("GetIntStatus", XHCI), OK, "0 0 0"),
    ([old("SetIntPriority", XHCI, 0x40)], old("GetIntPriority", XHCI), 0x40, ""),
    ([], old("SetIntPriority", XHCI, 0xFF), BAD_ARGUMENT, ""),
    ([old("RouteIntToCpu", XHCI, 0), old("RouteIntToCpu", XHCI, 2)], old("QueryIntRoute", XHCI), 0x05, ""),
    ([old("RouteIntToCpu", XHCI, 0), old("RouteIntToCpu", XHCI, 2), old("UnrouteIntFromCpu", XHCI, 0)],
     old("QueryIntRoute", XHCI), 0x04, ""),
    ([], old("RouteIntToCpu", 25, 1), NOT_ROUTABLE, ""),
    ([], old("QueryIntRoute", 25), NOT_ROUTABLE, ""),
    ([old("SetPriorityMask", 0x80)], old("GetPriorityMask"), 0x80, ""),
    ([], old("GetRunningPriority"), 0, ""),
    ([], old("GetHighestPending"), 0, ""),
    ([], old("GetControllerInfo"), OK, f"{LINES} 1"),
    ([], old("EnableInt", LINES), BAD_NUMBER, ""),
    ([], old("GetIntPriority", LINES), BAD_NUMBER, ""),
])
def test_the_other_calls_do_at_the_gic_what_they_did(run, before, call, answer, detail):
    step = run(TREE, OPEN, *before, call)[-1]
    assert (result(step), step["detail"]) == (answer, detail)


@pytest.mark.parametrize("call, edge", [("SetIntTriggerEdge", "yes"), ("SetIntTriggerLevel", "no")])
def test_the_trigger_calls_set_the_lines_trigger(run, call, edge):
    steps = run(TREE, OPEN, old("SetIntTriggerEdge" if edge == "no" else "SetIntTriggerLevel", XHCI), old(call, XHCI),
                f"line={XHCI}")
    assert (result(steps[2]), steps[3]["edge"]) == (OK, edge)
