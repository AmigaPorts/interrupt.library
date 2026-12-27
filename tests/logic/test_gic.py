# SPDX-License-Identifier: MPL-2.0
"""gic-400.intc under interrupt.library: what adding and removing servers does to a line of the GIC, how its
dispatcher serves lines that ring, the attributes, and the storm guard."""
from __future__ import annotations

import pytest

from conftest import (ACTIVE_LOW, BAD_ARGUMENT, BAD_NUMBER, DEFAULT_PRIORITY, EDGE, GUARD_ON, GUARD_STORMED, NOT_FOUND,
                      NO_CONTROLLER, NO_LINE, OK, STORM_LIMIT, STORM_WINDOW_US, TRIGGER, UNCHECKED, UNSUPPORTED, result)

pytestmark = pytest.mark.logic

TREE = "cm4-guest"
START = ("phandle=1", "specifier=1,9,4")    # any question to the GIC starts its module
XHCI, UART = 208, 153                       # two of the CM4's lines
CPU_68K = 1


def state(step: dict[str, str]) -> tuple:
    """A line's registers and target: enabled, edge, priority, CPUs, target."""
    return (step["enabled"], step["edge"], int(step["priority"]), int(step["cpus"]), step["target"])


def test_a_server_enables_its_line_for_the_68k(run):
    """And is itself what the dispatcher calls: nothing of the library stands in between."""
    steps = run(TREE, *START, f"line={XHCI}", f"add={XHCI},0,0", f"line={XHCI}")
    assert state(steps[2]) == ("no", "no", 0, 0, "none")
    assert result(steps[3]) == OK
    assert state(steps[4]) == ("yes", "no", DEFAULT_PRIORITY, CPU_68K, "server0")
    assert int(steps[4]["guard"]) == GUARD_ON


def test_an_edge_line_is_set_to_edge(run):
    assert state(run(TREE, *START, f"add={XHCI},{EDGE},0", f"line={XHCI}")[3])[1] == "yes"


def test_the_last_server_gone_disables_the_line(run):
    steps = run(TREE, *START, f"add={XHCI},0,0", f"rem={XHCI},0", f"line={XHCI}", f"rem={XHCI},0")
    assert result(steps[3]) == OK
    assert state(steps[4])[0::3] == ("no", 0) and steps[4]["target"] == "none"
    assert result(steps[5]) == NOT_FOUND


def test_the_gic_has_no_falling_edge_and_no_low_level(run):
    steps = run(TREE, *START, f"add={XHCI},{ACTIVE_LOW},0", f"line={XHCI}", f"get={XHCI}")
    assert result(steps[2]) == UNSUPPORTED
    assert (steps[3]["enabled"], steps[3]["target"], steps[4]["servers"]) == ("no", "none", "0")


@pytest.mark.parametrize("step, error", [
    ("add=320,0,0", BAD_NUMBER),            # behind the GIC's last line, and nobody else's
    ("add=208,8,0", BAD_ARGUMENT),          # a flag that does not exist
    ("rem=320,0", BAD_NUMBER),
    ("rem=208,0", NOT_FOUND),
    ("enable=320", BAD_NUMBER),
    ("enable=208", NOT_FOUND),              # a line without a server: nobody would clear its device
    ("disable=5000", BAD_NUMBER),
])
def test_what_cannot_be_done_is_refused(run, step, error):
    assert result(run(TREE, *START, step)[2]) == error


def test_a_line_that_rings_is_served_and_ended(run):
    """The server gets the line's number in D0, as with gic400.library; Exec learns that the interrupt was the GIC's."""
    step = run(TREE, *START, f"add={XHCI},0,0", f"ring={XHCI}")[3]
    assert (step["claimed"], step["ran"], int(step["ended"]), int(step["left"])) == ("yes", f"0:{XHCI}", XHCI, NO_LINE)


def test_every_line_that_rings_is_served_in_one_pass(run):
    step = run(TREE, *START, f"add={XHCI},0,0", f"add={UART},0,1", f"ring={UART},{XHCI},{UART}")[4]
    assert step["ran"] == f"0:{XHCI} 1:{UART}", "each server at its last run"
    assert (step["calls.0"], step["calls.1"], int(step["ended"])) == ("1", "2", UART)


def test_without_a_line_the_interrupt_is_not_the_gics(run):
    """Exec then goes on to the next server of level 6."""
    assert run(TREE, *START, f"add={XHCI},0,0", "none")[3]["claimed"] == "no"


def test_two_servers_share_a_line(run):
    """interrupt.library's runner calls both, the higher priority first, each with the line's number."""
    steps = run(TREE, *START, "server=1,5,1", f"add={UART},0,0", f"add={UART},0,1", f"line={UART}", f"ring={UART}",
                f"get={UART}")
    assert (result(steps[3]), result(steps[4])) == (OK, OK)
    assert steps[5]["target"] == "runner"
    assert (steps[6]["claimed"], steps[6]["ran"]) == ("yes", f"1:{UART} 0:{UART}")
    assert steps[7]["servers"] == "2"


def test_all_servers_of_a_line_run_whoever_claims(run):
    """A UART's server that finds nothing must not keep its neighbour's interrupt from being served."""
    steps = run(TREE, *START, "server=0,0,0", "server=1,5,1", "server=2,9,0", *(f"add={UART},0,{id}" for id in range(3)),
                f"ring={UART}")
    assert (steps[8]["claimed"], steps[8]["ran"]) == ("yes", f"2:{UART} 1:{UART} 0:{UART}")


def test_the_server_that_stays_is_called_directly_again(run):
    steps = run(TREE, *START, f"add={UART},0,0", f"add={UART},0,1", f"rem={UART},0", f"line={UART}", f"ring={UART}",
                f"rem={UART},1", f"line={UART}")
    assert steps[5]["target"] == "server1"
    assert steps[6]["ran"] == f"1:{UART}"
    assert (steps[8]["enabled"], steps[8]["target"]) == ("no", "none")


def test_the_same_server_twice_is_one_server(run):
    steps = run(TREE, *START, f"add={UART},0,0", f"add={UART},0,0", f"get={UART}", f"line={UART}")
    assert (result(steps[3]), steps[4]["servers"], steps[5]["target"]) == (OK, "1", "server0")


def test_one_server_may_serve_several_lines(run):
    """gic400.library allowed it, and drivers built for it do it: the library never links a server's own node."""
    steps = run(TREE, *START, f"add={UART},0,0", f"add={XHCI},0,0", f"add={XHCI},0,1", f"ring={UART}", f"ring={XHCI}",
                f"rem={XHCI},0", f"ring={UART}", f"ring={XHCI}")
    assert [result(step) for step in steps[2:5]] == [OK, OK, OK]
    assert [steps[index]["ran"] for index in (5, 6, 8, 9)] == [f"0:{UART}", f"0:{XHCI} 1:{XHCI}", f"0:{UART}", f"1:{XHCI}"]


def test_servers_of_one_line_agree_on_its_trigger(run):
    steps = run(TREE, *START, f"add={UART},0,0", f"add={UART},{EDGE},1", f"get={UART}")
    assert result(steps[3]) == TRIGGER
    assert (steps[4]["servers"], steps[4]["flags"]) == ("1", "0")


def test_a_line_left_routed_by_a_driver_before_a_reset_is_taken_off_the_68k(run):
    """The distributor keeps its state across a reset of the 68k. Other CPUs' bits are not this module's."""
    steps = run(TREE, f"routed={XHCI},3", f"routed={UART},1", *START, f"line={XHCI}", f"line={UART}")
    assert (int(steps[4]["cpus"]), int(steps[5]["cpus"])) == (2, 0)


def test_the_attributes_of_a_line(run):
    steps = run(TREE, *START, f"add={XHCI},{EDGE},0", f"get={XHCI}", f"set={XHCI},priority,64", f"set={XHCI},pending,1",
                f"disable={XHCI}", f"get={XHCI}", f"enable={XHCI}", f"get={XHCI}")
    first, second, third = steps[3], steps[7], steps[9]
    assert (first["controller"], int(first["line"]), first["servers"], int(first["flags"])) == ("ARM GIC-400", XHCI, "1", EDGE)
    assert (first["enabled"], first["pending"], int(first["priority"]), int(first["cpus"])) == \
        ("1", "0", DEFAULT_PRIORITY, CPU_68K)
    assert (first["unclaimed"], first["stormed"]) == ("0", "0")
    assert (steps[4]["changed"], steps[5]["changed"], result(steps[6]), result(steps[8])) == ("1", "1", OK, OK)
    assert (second["enabled"], second["pending"], second["priority"]) == ("0", "1", "64")
    assert third["enabled"] == "1"


def test_a_cpu_of_its_own_cannot_be_given_other_cpus(run):
    """Lines below 32 belong to one CPU each."""
    steps = run(TREE, *START, "set=25,cpus,2", f"set={XHCI},cpus,2", f"get={XHCI}")
    assert (steps[2]["changed"], steps[3]["changed"], steps[4]["cpus"]) == ("0", "1", "2")


def test_a_number_nobody_has_has_no_attributes(run):
    assert "line" not in run(TREE, *START, "get=5000")[2]


# The storm guard: a line that rings without a server claiming it would keep the 68k in level 6 for good.

def storm(run, *before: str, rings: int = STORM_LIMIT + 50, flags: int = 0, claims: int = 0):
    """A line whose server answers @claims, rung @rings times at most; the steps from the storm on."""
    return run(TREE, *before, *START, f"server=0,0,{claims}", f"add={XHCI},{flags},0", f"storm={XHCI},{rings}",
               f"line={XHCI}", f"get={XHCI}")[len(before) + 4:]


def test_a_line_nobody_claims_is_disabled_after_the_limit(run):
    rung, line, attributes = storm(run)
    assert int(rung["rings"]) == STORM_LIMIT
    assert (line["enabled"], int(line["guard"])) == ("no", GUARD_ON | GUARD_STORMED)
    assert (attributes["enabled"], attributes["stormed"], int(attributes["unclaimed"])) == ("0", "1", STORM_LIMIT)


def test_a_claimed_line_may_ring_as_often_as_it_likes(run):
    rung, line, attributes = storm(run, claims=1)
    assert (int(rung["rings"]), line["enabled"], attributes["unclaimed"]) == (STORM_LIMIT + 50, "yes", "0")


def test_fewer_rings_than_the_limit_are_no_storm(run):
    rung, line, attributes = storm(run, rings=STORM_LIMIT - 1)
    assert (line["enabled"], attributes["stormed"], int(attributes["unclaimed"])) == ("yes", "0", STORM_LIMIT - 1)


def test_the_count_starts_again_when_the_window_is_over(run):
    """A shared line with a quiet device rings unclaimed now and then, for years."""
    steps = run(TREE, *START, "server=0,0,0", f"add={XHCI},0,0", f"storm={XHCI},{STORM_LIMIT - 1}",
                f"time={STORM_WINDOW_US + 1}", f"storm={XHCI},{STORM_LIMIT - 1}", f"get={XHCI}")
    assert (steps[7]["enabled"], int(steps[7]["unclaimed"])) == ("1", STORM_LIMIT - 1)


def test_the_window_is_kept_across_the_clocks_wrap(run):
    steps = run(TREE, "time=0xfffffff0", *START, "server=0,0,0", f"add={XHCI},0,0", f"storm={XHCI},500", "time=16",
                f"storm={XHCI},600", f"get={XHCI}")
    assert (int(steps[7]["rings"]), steps[8]["stormed"]) == (500, "1")


def test_enabling_the_line_ends_the_storm(run):
    steps = run(TREE, *START, "server=0,0,0", f"add={XHCI},0,0", f"storm={XHCI},2000", f"enable={XHCI}", f"line={XHCI}",
                f"get={XHCI}", f"storm={XHCI},2000")
    assert (steps[6]["enabled"], int(steps[6]["guard"])) == ("yes", GUARD_ON)
    assert (steps[7]["stormed"], steps[7]["unclaimed"]) == ("0", "0")
    assert int(steps[8]["rings"]) == STORM_LIMIT, "the guard is on again"


def test_enabling_and_disabling_a_quiet_line_takes_no_disable(run):
    """A driver may do both for every interrupt, and each Disable() is a write on the Amiga's bus."""
    steps = run(TREE, *START, f"add={XHCI},0,0", f"disable={XHCI}", f"enable={XHCI}", f"line={XHCI}")
    assert (result(steps[3]), result(steps[4]), steps[5]["enabled"]) == (OK, OK, "yes")
    assert (steps[3]["disables"], steps[4]["disables"]) == ("0", "0")


def test_enabling_a_line_forgets_the_rings_nobody_claimed(run):
    """Fewer than a storm: the count is reset, under the one Disable() that is left for it."""
    steps = run(TREE, *START, "server=0,0,0", f"add={XHCI},0,0", f"storm={XHCI},3", f"get={XHCI}", f"enable={XHCI}",
                f"get={XHCI}")
    assert (steps[5]["unclaimed"], steps[7]["unclaimed"], steps[7]["enabled"]) == ("3", "0", "1")
    assert steps[6]["disables"] == "1"


def test_an_unchecked_server_takes_the_guard_off_its_line(run):
    """For a server whose answer cannot be trusted: those added through gic400.library's AddIntServerEx()."""
    rung, line, attributes = storm(run, flags=UNCHECKED)
    assert (int(rung["rings"]), line["enabled"], int(line["guard"])) == (STORM_LIMIT + 50, "yes", 0)
    assert attributes["stormed"] == "0"


def test_an_unchecked_server_that_joins_takes_the_guard_off_too(run):
    steps = run(TREE, *START, "server=0,0,0", "server=1,0,0", f"add={UART},0,0", f"line={UART}",
                f"add={UART},{UNCHECKED},1", f"line={UART}", f"storm={UART},1500")
    assert (int(steps[5]["guard"]), int(steps[7]["guard"]), int(steps[8]["rings"])) == (GUARD_ON, 0, 1500)


def test_an_unchecked_server_that_joins_a_stormed_line_is_not_guarded_once_it_is_enabled(run):
    steps = run(TREE, *START, "server=0,0,0", "server=1,0,0", f"add={XHCI},{EDGE},0", f"storm={XHCI},1500",
                f"add={XHCI},{EDGE | UNCHECKED},1", f"line={XHCI}", f"enable={XHCI}", f"line={XHCI}",
                f"storm={XHCI},1500", f"get={XHCI}")
    assert (int(steps[5]["rings"]), int(steps[7]["guard"])) == (STORM_LIMIT, GUARD_STORMED)
    assert (steps[9]["enabled"], int(steps[9]["guard"])) == ("yes", 0)
    assert (int(steps[10]["rings"]), steps[11]["enabled"], steps[11]["stormed"]) == (1500, "1", "0")


def test_a_stormed_line_enabled_with_the_old_call_is_still_guarded(run):
    """EnableInt() writes the GIC's bit alone. The storm that goes on must not keep the 68k in level 6."""
    steps = run(TREE, *START, "library=gic400.library", "server=0,0,0", f"add={XHCI},{EDGE},0", f"storm={XHCI},1500",
                f"old=EnableInt,{XHCI},0,0", f"line={XHCI}", f"storm={XHCI},1500", f"line={XHCI}")
    assert (steps[7]["enabled"], steps[9]["enabled"]) == ("yes", "no")
    assert int(steps[8]["rings"]) == 1


def test_two_servers_that_both_decline_are_a_storm(run):
    steps = run(TREE, *START, "server=0,0,0", "server=1,0,0", f"add={UART},0,0", f"add={UART},0,1",
                f"storm={UART},1500")
    assert int(steps[6]["rings"]) == STORM_LIMIT


def test_without_a_clock_no_line_is_guarded(run):
    rung, line, _ = storm(run, "clock=off")
    assert (int(rung["rings"]), line["enabled"], int(line["guard"])) == (STORM_LIMIT + 50, "yes", 0)


# What keeps the module from starting

def test_an_old_gic400_library_keeps_the_gic(run):
    """Each driver takes the whole GIC: the module must not start beside one."""
    steps = run(TREE, "old-gic400", *START, "controllers", "library=gic400.library", "library=gic-400.intc")
    assert (result(steps[2]), steps[3]["controllers"]) == (NO_CONTROLLER, "0")
    assert (steps[4]["opened"], steps[4]["version"], steps[5]["opened"]) == ("yes", "1", "no")


def test_a_second_copy_of_the_module_does_not_start_and_takes_no_line(run):
    """A copy in a Kickstart image beside Emu68's own: it would take every line off the 68k's CPU."""
    steps = run(TREE, *START, f"add={XHCI},{EDGE},0", "second=gic-400.intc", f"line={XHCI}", "held")
    assert steps[3]["started"] == "no"
    assert (steps[4]["enabled"], int(steps[4]["cpus"]), steps[4]["target"]) == ("yes", CPU_68K, "server0")
    alone = run(TREE, *START, f"add={XHCI},{EDGE},0", f"line={XHCI}", "held")[4]
    assert (steps[5]["bytes"], steps[5]["level6"]) == (alone["bytes"], alone["level6"])


def test_without_memory_the_module_does_not_start_and_a_later_question_starts_it(run):
    steps = run(TREE, "phandle=1", "fail=1", "specifier=1,9,4", "specifier=1,9,4")
    assert (result(steps[2]), result(steps[3])) == (NO_CONTROLLER, OK)


def test_without_interrupt_library_the_gics_module_does_not_open(run):
    steps = run(TREE, "missing=interrupt.library", "library=interrupt.library", "library=gic-400.intc",
                "library=gic400.library", library=False)
    assert [step["opened"] for step in steps[1:]] == ["no", "no", "no"]


def test_a_gic_that_cannot_be_registered_keeps_the_module_closed_until_it_can(run):
    """Another controller has the GIC's node. Once that is gone, the next open registers the GIC."""
    steps = run(TREE, "phandle=1", "collector=8,0", "library=gic-400.intc", "controllers", "uncollect",
                "library=gic-400.intc", "controllers")
    assert (steps[2]["opened"], steps[3]["controllers"]) == ("no", "1")
    assert (steps[5]["opened"], steps[6]["controllers"]) == ("yes", "1")
    assert steps[6]["controller.0"].startswith("ARM GIC-400|")
