# SPDX-License-Identifier: MPL-2.0
"""bcm2712-mip.intc: a MIP block of a Pi 5 as the controller that takes a root port's message interrupts. Which
messages it hands out, what a device is told to write for each, where a server ends up (on the GIC's line of the
message, as it is), and that the block Emu68 keeps for the RP1 is left alone. The registers are the model's
(logic/model.c). A message is printed as "<number>|<flags>|<address>|<value>"."""
from __future__ import annotations

import pytest

from conftest import (BAD_NUMBER, BLOCK, BUSY, DEVTREE, EDGE, FIRST_FREE_NUMBER, GUARD_ON, NO_CONTROLLER, NO_MESSAGES,
                      OK, UNCHECKED, result)

pytestmark = pytest.mark.logic

TREE = "pi5-guest"
MIP1 = "open=/axi/msi-controller@1000131000"    # the slot's block: 8 messages, the values 8 to 15
MIP0 = "open=/axi/msi-controller@1000130000"    # the RP1's block, which Emu68 marks "reserved"
MESSAGES = 8
FIRST_VALUE = 8                                 # brcm,msi-offset
ADDRESS = "0xfffffff000"                        # the block's second "reg": a PCI address
REGISTERS = 0xF6131000                          # its first "reg", as the 68k reaches it
FIRST = FIRST_FREE_NUMBER
FIRST_SPI_LINE = 32
GIC_FIRST = FIRST_SPI_LINE + 0xF7 + FIRST_VALUE  # the GIC line of the block's line 0, as Linux counts it
ALL = 0xFFFFFFFF


def messages(step: dict[str, str]) -> list[tuple[int, int, str, int]]:
    """The messages a step got: number, flags, address, value."""
    found = []
    while f"message.{len(found)}" in step:
        number, flags, address, value = step[f"message.{len(found)}"].split("|")
        found.append((int(number), int(flags), address, int(value, 16)))
    return found


def message(line: int) -> tuple[int, int, str, int]:
    """What the block answers for one of its lines."""
    return (FIRST + line, EDGE, ADDRESS, FIRST_VALUE + line)


def test_the_first_request_loads_the_module_which_sets_the_block_up(run):
    """Every message an edge, all of them for the ARM cores and none for the firmware's processor, as Linux does."""
    steps = run(TREE, MIP1, "messages=1,0", "map", "mip=0", "controllers")
    assert result(steps[1]) == OK
    assert (steps[2]["mips"], int(steps[2]["mip.0"], 16)) == ("1", REGISTERS)
    setup = {name: int(value, 16) for name, value in steps[3].items() if name not in ("balanced", "disables")}
    assert (setup["edge_low"], setup["edge_high"]) == (ALL, ALL)
    assert (setup["host_mask_low"], setup["host_mask_high"]) == (0, 0)
    assert (setup["vpu_mask_low"], setup["vpu_mask_high"]) == (ALL, ALL)
    assert steps[4]["controller.1"] == f"MIP|msi-controller@1000131000|{FIRST}|{MESSAGES}"


def test_a_message_is_the_tree_s_address_and_a_value_from_the_offset_on(run):
    steps = run(TREE, MIP1, "messages=3,0")
    assert messages(steps[1]) == [message(0), message(1), message(2)]


def test_the_block_has_as_many_messages_as_the_tree_says(run):
    """All or none: a request for more than are free takes none."""
    steps = run(TREE, MIP1, f"messages={MESSAGES + 1},0", f"messages={MESSAGES},0", "messages=1,0")
    assert result(steps[1]) == NO_MESSAGES
    assert messages(steps[2]) == [message(line) for line in range(MESSAGES)]
    assert result(steps[3]) == NO_MESSAGES


def test_a_block_s_first_value_is_a_multiple_of_its_count(run):
    """A device adds the index to the first value in its low bits. The values start at 8, so here the lines are
    aligned as the values are. One single message first: the block of four cannot start at line 0."""
    steps = run(TREE, MIP1, "messages=1,0", f"messages=4,{BLOCK}", f"messages=2,{BLOCK}", f"messages=2,{BLOCK}")
    assert messages(steps[1]) == [message(0)]
    assert messages(steps[2]) == [message(line) for line in (4, 5, 6, 7)]
    assert messages(steps[3]) == [message(2), message(3)]
    assert result(steps[4]) == NO_MESSAGES


@pytest.mark.parametrize("count, taken", [(8, OK), (16, NO_MESSAGES)])
def test_the_largest_block_is_the_whole_block(run, count, taken):
    assert result(run(TREE, MIP1, f"messages={count},{BLOCK}")[1]) == taken


def test_a_message_given_back_is_handed_out_again(run):
    steps = run(TREE, MIP1, f"messages={MESSAGES},0", "free=2,1", "messages=1,0")
    assert result(steps[2]) == OK
    assert messages(steps[3]) == [message(2)]


def test_a_server_goes_onto_the_gic_s_line_of_the_message_as_it_is(run):
    """Nothing of the module is on the line: the GIC calls the driver's server. The line is an edge and is checked
    by the storm guard unless the server is added unchecked."""
    line = 3
    steps = run(TREE, MIP1, f"messages={MESSAGES},0", f"add={FIRST + line},{EDGE},0", f"line={GIC_FIRST + line}",
                f"ring={GIC_FIRST + line}")
    assert result(steps[2]) == OK
    assert (steps[3]["enabled"], steps[3]["edge"], steps[3]["target"], int(steps[3]["guard"])) == \
        ("yes", "yes", "server0", GUARD_ON)
    assert (steps[4]["claimed"], steps[4]["ran"]) == ("yes", f"0:{GIC_FIRST + line}")


def test_an_unchecked_server_is_unchecked_at_the_gic(run):
    steps = run(TREE, MIP1, "messages=1,0", f"add={FIRST},{EDGE | UNCHECKED},0", f"line={GIC_FIRST}")
    assert result(steps[2]) == OK
    assert (steps[3]["enabled"], int(steps[3]["guard"])) == ("yes", 0)


def test_the_last_server_gone_disables_the_gic_s_line(run):
    steps = run(TREE, MIP1, "messages=1,0", f"add={FIRST},{EDGE},0", f"rem={FIRST},0", f"line={GIC_FIRST}", "free=0,1")
    assert result(steps[3]) == OK
    assert (steps[4]["enabled"], steps[4]["target"]) == ("no", "none")
    assert result(steps[5]) == OK


def test_a_line_is_held_back_and_let_through_at_the_gic(run):
    steps = run(TREE, MIP1, "messages=1,0", f"add={FIRST},{EDGE},0", f"disable={FIRST}", f"line={GIC_FIRST}",
                f"enable={FIRST}", f"line={GIC_FIRST}")
    assert (result(steps[3]), steps[4]["enabled"]) == (OK, "no")
    assert (result(steps[5]), steps[6]["enabled"]) == (OK, "yes")


def test_holding_a_line_back_and_letting_it_through_takes_no_disable(run):
    """A driver does both for every interrupt, and through two controllers here. Each Disable() is a write on the
    Amiga's bus: seven pairs on this way cost an NVMe drive in the slot 14% of its 4 KB reads."""
    steps = run(TREE, MIP1, "messages=1,0", f"add={FIRST},{EDGE | UNCHECKED},0", f"disable={FIRST}", f"enable={FIRST}")
    assert (result(steps[3]), result(steps[4])) == (OK, OK)
    assert (steps[3]["disables"], steps[4]["disables"]) == ("0", "0")


def test_a_line_that_nobody_set_aside_takes_no_server(run):
    steps = run(TREE, MIP1, "messages=1,0", f"add={FIRST + 1},{EDGE},0", f"line={GIC_FIRST + 1}")
    assert result(steps[2]) == BAD_NUMBER
    assert steps[3]["enabled"] == "no"


def test_a_message_with_a_server_is_not_given_back(run):
    steps = run(TREE, MIP1, "messages=1,0", f"add={FIRST},{EDGE},0", "free=0,1")
    assert result(steps[3]) == BUSY


def test_no_specifier_names_a_line_of_the_block(run):
    steps = run(TREE, MIP1, "messages=1,0", "specifier=0,1")
    assert result(steps[2]) == DEVTREE


def test_the_rp1_s_block_is_emu68_s_and_gets_no_controller(run):
    """MIP0 is marked "reserved". The module registers nothing for it and writes none of its registers."""
    steps = run(TREE, MIP0, "messages=1,0", "map")
    assert result(steps[1]) == NO_CONTROLLER
    assert steps[2]["mips"] == "1"      # the slot's block, which the module registered when it was opened


def test_a_block_the_module_could_not_register_is_registered_at_its_next_open(run):
    """Without memory for the block the first request finds no controller. The next opens the module again, which
    registers what it could not, once."""
    steps = run(TREE, MIP1, "fail=1", "messages=1,0", "messages=1,0", "messages=1,0", "controllers")
    assert result(steps[2]) == NO_CONTROLLER
    assert (messages(steps[3]), messages(steps[4])) == ([message(0)], [message(1)])
    assert (steps[5]["controllers"], steps[5]["controller.1"]) == ("2", f"MIP|msi-controller@1000131000|{FIRST}|{MESSAGES}")


def test_the_registers_are_set_up_before_the_controller_is_registered(run):
    """From the registration on another task can get messages. To see the order, the registration fails here: there is
    memory for the module's record of the MIP, and none for the library's table of its lines. The GIC's module is
    loaded first, so that these are the next two allocations."""
    steps = run(TREE, "phandle=1", "specifier=1,9,4", MIP1, "fail-after=1", "messages=1,0", "mip=0", "controllers",
                "messages=1,0")
    assert (result(steps[1]), result(steps[4])) == (OK, NO_CONTROLLER)
    assert (int(steps[5]["edge_low"], 16), int(steps[5]["vpu_mask_low"], 16)) == (ALL, ALL)
    assert steps[6]["controllers"] == "1"       # the GIC alone
    assert result(steps[7]) == OK


def test_a_bus_without_size_cells_has_the_specification_s_one(run):
    """trees/mip-default-cells.dts: "reg" has entries of three cells, and the address is in the second."""
    steps = run("mip-default-cells", "open=/default-cells@2000000000/msi-controller@2000000000", "messages=2,0")
    assert result(steps[1]) == OK
    assert [(address, value) for _, _, address, value in messages(steps[1])] == [("0x1234567000", 0), ("0x1234567000", 1)]
