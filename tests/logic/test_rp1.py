# SPDX-License-Identifier: MPL-2.0
"""rp1.intc: a line of the RP1 from the driver's server to the GIC. What it writes to the line's register, and in
which order; what the GIC then calls; who acknowledges. The registers are the model's (logic/model.c), which
records each write: "set", "clear" (the copies that change single bits) or "whole", as "<rp1>.<line> <bits>"."""
from __future__ import annotations

import pytest

from conftest import (ACTIVE_LOW, BAD_NUMBER, EDGE, FIRST_FREE_NUMBER, GUARD_ON, NO_CONTROLLER, OK, RP1_ACK,
                      RP1_ACK_ENABLE, RP1_ENABLE, STORM_LIMIT, TRIGGER, UNCHECKED, UNSUPPORTED, calls, result)

pytestmark = pytest.mark.logic

TREE = "pi5-guest"
RP1 = "/axi/pcie@1000120000/rp1"
USB = (f"open={RP1}/usb@200000", "resolve=0")       # line 31, an edge: starts rp1.intc
USB_LINE, GPIO_LINE = 31, 0                         # the xHCI's edge line, and a level line of the GPIO block
USB_NUMBER, GPIO_NUMBER = FIRST_FREE_NUMBER + USB_LINE, FIRST_FREE_NUMBER + GPIO_LINE
FIRST_SPI_LINE = 32
MESSAGE_0 = FIRST_SPI_LINE + 0x80                   # the GIC line of the RP1's message 0, from the tree's msi-ranges
USB_GIC, GPIO_GIC = MESSAGE_0 + USB_LINE, MESSAGE_0 + GPIO_LINE
EMU68_LEFT = RP1_ENABLE | RP1_ACK_ENABLE            # how Emu68 leaves the lines it has enabled at boot


def writes(line: int, *steps: tuple[str, int], rp1: int = 0) -> list[str]:
    """The record of writes to one line."""
    return [f"{kind} {rp1}.{line} {bits:#x}" for kind, bits in steps]


def no_whole_writes(steps: list[dict[str, str]]):
    """Fail if a step wrote a line's register as a whole."""
    assert not [call for step in steps for call in calls(step) if call.startswith("whole")]


@pytest.mark.parametrize("left", [0, EMU68_LEFT, RP1_ENABLE], ids=["untouched", "as Emu68 leaves it", "enabled only"])
def test_an_edge_line_goes_to_the_gic_with_the_drivers_own_server(run, left):
    """Off first; no acknowledge wanted; the server on the GIC's line; one acknowledge to free a line that was left
    waiting; on. Nothing of this module is called when the line rings."""
    steps = run(TREE, f"preset=0,{USB_LINE},{left}", *USB, f"add={USB_NUMBER},{EDGE},0", f"rp1=0,{USB_LINE}",
                f"line={USB_GIC}")
    assert result(steps[3]) == OK
    assert calls(steps[3]) == writes(USB_LINE, ("clear", RP1_ENABLE), ("clear", RP1_ACK_ENABLE), ("set", RP1_ACK),
                                     ("set", RP1_ENABLE))
    assert int(steps[4]["register"], 16) == RP1_ENABLE
    assert (steps[5]["enabled"], steps[5]["edge"], steps[5]["target"], int(steps[5]["guard"])) == \
        ("yes", "yes", "server0", GUARD_ON)
    no_whole_writes(steps)


@pytest.mark.parametrize("left", [0, EMU68_LEFT, RP1_ENABLE], ids=["untouched", "as Emu68 leaves it", "enabled only"])
def test_a_level_line_goes_to_the_gic_behind_the_modules_glue(run, left):
    """The RP1 sends one message and waits for the acknowledge, which the glue gives after the server. The message
    is an edge at the GIC, whatever the line is."""
    steps = run(TREE, f"preset=0,{GPIO_LINE},{left}", *USB, f"add={GPIO_NUMBER},0,0", f"rp1=0,{GPIO_LINE}",
                f"line={GPIO_GIC}")
    assert result(steps[3]) == OK
    assert calls(steps[3]) == writes(GPIO_LINE, ("clear", RP1_ENABLE), ("set", RP1_ACK_ENABLE), ("set", RP1_ACK),
                                     ("set", RP1_ENABLE))
    assert int(steps[4]["register"], 16) == RP1_ENABLE | RP1_ACK_ENABLE
    assert (steps[5]["enabled"], steps[5]["edge"], steps[5]["target"]) == ("yes", "yes", "glue")
    no_whole_writes(steps)


def test_an_edge_line_that_rings_runs_the_server_and_nothing_is_acknowledged(run):
    steps = run(TREE, *USB, f"add={USB_NUMBER},{EDGE},0", f"ring={USB_GIC}", f"rp1=0,{USB_LINE}")
    assert (steps[3]["claimed"], steps[3]["ran"]) == ("yes", f"0:{USB_GIC}")
    assert calls(steps[3]) == [] and int(steps[4]["glue_wrote"], 16) == 0


def test_a_level_line_that_rings_is_acknowledged_after_its_server(run):
    """Through the copy that sets bits, so the line's other bits stay."""
    steps = run(TREE, *USB, f"add={GPIO_NUMBER},0,0", f"rp1=0,{GPIO_LINE}", f"ring={GPIO_GIC}", f"rp1=0,{GPIO_LINE}")
    assert int(steps[3]["glue_wrote"], 16) == 0
    assert (steps[4]["claimed"], steps[4]["ran"]) == ("yes", f"0:{GPIO_GIC}")
    assert int(steps[5]["glue_wrote"], 16) == RP1_ACK
    assert int(steps[5]["register"], 16) == RP1_ENABLE | RP1_ACK_ENABLE


def test_a_level_line_nobody_claims_is_acknowledged_too_and_the_gic_learns_it(run):
    """Without the acknowledge the line would be dead; the answer goes on to the storm guard."""
    steps = run(TREE, *USB, "server=0,0,0", f"add={GPIO_NUMBER},0,0", f"ring={GPIO_GIC}", f"rp1=0,{GPIO_LINE}",
                f"get={GPIO_NUMBER}")
    assert int(steps[5]["glue_wrote"], 16) == RP1_ACK
    assert steps[6]["unclaimed"] == "1"


def test_the_last_server_gone_stops_the_line_and_frees_the_gics(run):
    steps = run(TREE, *USB, f"add={USB_NUMBER},{EDGE},0", f"rem={USB_NUMBER},0", f"line={USB_GIC}", f"rp1=0,{USB_LINE}")
    assert result(steps[3]) == OK
    assert calls(steps[3]) == writes(USB_LINE, ("clear", RP1_ENABLE))
    assert (steps[4]["enabled"], steps[4]["target"], int(steps[5]["register"], 16)) == ("no", "none", 0)


def test_the_other_lines_are_never_written(run):
    """Emu68's own among them: line 6 here, as it leaves it."""
    steps = run(TREE, f"preset=0,6,{EMU68_LEFT}", *USB, f"add={USB_NUMBER},{EDGE},0", f"add={GPIO_NUMBER},0,1",
                f"rem={USB_NUMBER},0", f"rem={GPIO_NUMBER},1", "rp1=0,6")
    written = {call.split()[1] for step in steps for call in calls(step)}
    assert written == {f"0.{USB_LINE}", f"0.{GPIO_LINE}"}
    assert int(steps[7]["register"], 16) == EMU68_LEFT
    no_whole_writes(steps)


def test_two_servers_on_an_edge_line_put_the_librarys_runner_on_the_gic(run):
    """The server is on the GIC's line itself, so it is exchanged there. The RP1's line stays on: no register is
    written, and no edge is lost."""
    steps = run(TREE, *USB, "server=1,5,1", f"add={USB_NUMBER},{EDGE},0", f"add={USB_NUMBER},{EDGE},1", f"line={USB_GIC}",
                f"ring={USB_GIC}", f"rem={USB_NUMBER},1", f"line={USB_GIC}")
    assert calls(steps[4]) == [] and calls(steps[7]) == []
    assert (steps[5]["enabled"], steps[5]["target"]) == ("yes", "runner")
    assert [ran.split(":")[0] for ran in steps[6]["ran"].split()] == ["1", "0"]
    assert (steps[8]["enabled"], steps[8]["target"]) == ("yes", "server0")


def test_two_servers_on_a_level_line_stay_behind_the_glue(run):
    """Only what the glue calls changes: no register is written, and one acknowledge follows both servers."""
    steps = run(TREE, *USB, "server=1,5,0", f"add={GPIO_NUMBER},0,0", f"add={GPIO_NUMBER},0,1", f"line={GPIO_GIC}",
                f"rp1=0,{GPIO_LINE}", f"ring={GPIO_GIC}", f"rp1=0,{GPIO_LINE}")
    assert calls(steps[4]) == [] and steps[5]["target"] == "glue"
    assert steps[7]["claimed"] == "yes"
    assert [ran.split(":")[0] for ran in steps[7]["ran"].split()] == ["1", "0"]
    assert int(steps[8]["glue_wrote"], 16) == RP1_ACK


def test_the_rp1_has_no_falling_edge_and_no_low_level(run):
    steps = run(TREE, *USB, f"add={USB_NUMBER},{EDGE | ACTIVE_LOW},0", f"line={USB_GIC}")
    assert result(steps[2]) == UNSUPPORTED and calls(steps[2]) == []
    assert steps[3]["target"] == "none"


def test_a_gic_line_somebody_else_holds_another_way_leaves_the_rp1s_line_off(run):
    steps = run(TREE, *USB, "phandle=1", "specifier=1,9,4", f"add={USB_GIC},0,1", f"add={USB_NUMBER},{EDGE},0",
                f"rp1=0,{USB_LINE}", f"get={USB_NUMBER}", f"line={USB_GIC}")[4:]
    assert (result(steps[0]), result(steps[1])) == (OK, TRIGGER)
    assert int(steps[2]["register"], 16) & RP1_ENABLE == 0
    assert (steps[3]["servers"], steps[4]["target"]) == ("0", "server1")


def test_the_attributes_of_a_line_are_the_rp1s_and_its_gic_lines(run):
    """Whether it sends is the RP1's; pending and priority are asked of the GIC line that is its alone."""
    steps = run(TREE, *USB, f"add={USB_NUMBER},{EDGE},0", f"get={USB_NUMBER}", f"disable={USB_NUMBER}",
                f"get={USB_NUMBER}", f"set={USB_NUMBER},pending,1", f"line={USB_GIC}", f"enable={USB_NUMBER}")
    first = steps[3]
    assert (first["controller"], int(first["line"]), first["servers"], int(first["flags"])) == ("RP1", USB_LINE, "1", EDGE)
    assert (first["enabled"], first["pending"], first["stormed"]) == ("1", "0", "0")
    assert "cpus" not in first
    assert calls(steps[4]) == writes(USB_LINE, ("clear", RP1_ENABLE)) and steps[5]["enabled"] == "0"
    assert (steps[6]["changed"], steps[7]["pending"], steps[7]["enabled"]) == ("1", "yes", "yes")
    assert calls(steps[8]) == writes(USB_LINE, ("set", RP1_ENABLE))


def test_enabling_and_disabling_a_line_takes_no_disable(run):
    """Through the RP1 to its GIC line, and each Disable() is a write on the Amiga's bus."""
    steps = run(TREE, *USB, f"add={USB_NUMBER},{EDGE},0", f"disable={USB_NUMBER}", f"enable={USB_NUMBER}")
    assert (result(steps[3]), result(steps[4])) == (OK, OK)
    assert (steps[3]["disables"], steps[4]["disables"]) == ("0", "0")


def test_a_line_without_servers_has_only_what_the_rp1_knows(run):
    step = run(TREE, f"preset=0,{USB_LINE},{EMU68_LEFT}", *USB, f"get={USB_NUMBER}")[3]
    assert (step["enabled"], step["servers"]) == ("1", "0")
    assert "pending" not in step and "stormed" not in step


def test_a_storm_on_an_rp1_line_is_stopped_at_the_gic_and_ended_through_the_rp1s_number(run):
    steps = run(TREE, *USB, "server=0,0,0", f"add={USB_NUMBER},{EDGE},0", f"storm={USB_GIC},2000", f"get={USB_NUMBER}",
                f"enable={USB_NUMBER}", f"line={USB_GIC}", f"get={USB_NUMBER}")
    assert int(steps[4]["rings"]) == STORM_LIMIT
    assert steps[5]["stormed"] == "1"
    assert (result(steps[6]), steps[7]["enabled"], steps[8]["stormed"]) == (OK, "yes", "0")


def test_an_unchecked_server_is_unchecked_at_the_gic(run):
    steps = run(TREE, *USB, f"add={USB_NUMBER},{EDGE | UNCHECKED},0", f"line={USB_GIC}")
    assert (result(steps[2]), int(steps[3]["guard"])) == (OK, 0)


def test_an_unchecked_server_that_joins_a_level_line_takes_the_guard_off_the_gic(run):
    """The glue stays on the GIC's line; the flag reaches it all the same."""
    steps = run(TREE, *USB, "server=1,5,0", f"add={GPIO_NUMBER},0,0", f"line={GPIO_GIC}",
                f"add={GPIO_NUMBER},{UNCHECKED},1", f"line={GPIO_GIC}")
    assert (int(steps[4]["guard"]), steps[4]["target"]) == (GUARD_ON, "glue")
    assert (result(steps[5]), int(steps[6]["guard"]), steps[6]["target"]) == (OK, 0, "glue")


def test_an_rp1_whose_messages_no_controller_takes_is_not_registered(run):
    """With an old gic400.library the GIC's module does not start, so the RP1 has nowhere to send a line."""
    steps = run(TREE, "old-gic400", *USB, "controllers")
    assert (result(steps[2]), steps[3]["controllers"]) == (NO_CONTROLLER, "0")


# A second RP1 (tests/trees/two-rp1.dts): messages 8 to 35, message n is SPI 0x1c + n

SECOND = "/axi/pcie@1000140000/rp1"
SECOND_MESSAGE_0 = FIRST_SPI_LINE + 0x1C


def second_rp1(run, *given: str):
    """Steps on the two-RP1 tree after the second one's xHCI line is resolved: its number, its index in the model,
    and the steps' results."""
    steps = run("two-rp1", f"open={SECOND}/usb@200000", "resolve=0", "map", *given)
    index = next(index for index in range(int(steps[2]["rp1s"])) if int(steps[2][f"rp1.{index}"], 16) == 0xF8108000)
    return int(steps[1]["number"]), index, steps[3:]


def test_a_second_rp1_has_its_own_registers_and_its_own_gic_lines(run):
    number, _, _ = second_rp1(run)
    _, index, steps = second_rp1(run, f"add={number},{EDGE},0", f"line={SECOND_MESSAGE_0 + USB_LINE}",
                                 f"line={USB_GIC}", f"ring={SECOND_MESSAGE_0 + USB_LINE}")
    assert result(steps[0]) == OK
    assert calls(steps[0]) == writes(USB_LINE, ("clear", RP1_ENABLE), ("clear", RP1_ACK_ENABLE), ("set", RP1_ACK),
                                     ("set", RP1_ENABLE), rp1=index)
    assert (steps[1]["target"], steps[2]["target"]) == ("server0", "none")
    assert steps[3]["ran"] == f"0:{SECOND_MESSAGE_0 + USB_LINE}"


@pytest.mark.parametrize("interrupt", [0, 1], ids=["below the first message", "behind the last"])
def test_a_line_whose_message_nobody_takes_cannot_be_started(run, interrupt):
    node = (f"open={SECOND}/low@10000", f"resolve={interrupt}")
    number = int(run("two-rp1", *node)[1]["number"])
    steps = run("two-rp1", *node, f"add={number},0,0", f"get={number}")[2:]
    assert result(steps[0]) == BAD_NUMBER and calls(steps[0]) == []
    assert steps[1]["servers"] == "0"


def test_an_rp1_the_module_could_not_register_is_registered_at_its_next_open(run):
    """Without memory for one of two RP1s the module registers the other alone. The next question for the
    one left out opens the module again, which registers it, and the other is not registered twice."""
    node = (f"open={SECOND}/usb@200000", "resolve=0")
    steps = run("two-rp1", "fail=1", *node, "controllers", "resolve=0", "controllers")
    assert (result(steps[2]), steps[3]["controllers"]) == (NO_CONTROLLER, "2")
    assert (result(steps[4]), steps[5]["controllers"]) == (OK, "3")
    registered = [steps[5][f"controller.{index}"].split("|") for index in (1, 2)]
    assert [(name, node) for name, node, _, _ in registered] == [("RP1", "rp1"), ("RP1", "rp1")]
    assert [int(first) for _, _, first, _ in registered] == [FIRST_FREE_NUMBER, FIRST_FREE_NUMBER + 64]
