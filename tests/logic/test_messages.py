# SPDX-License-Identifier: MPL-2.0
"""Message interrupts (MSI and MSI-X of PCI): AllocInterruptMessages() and FreeInterruptMessages(), with the test
program's own controller (logic/interrupt.c, the "collector") as the one that takes messages. Its first lines do,
each with one address and the value 0x40 + line. No controller of the library's own modules takes messages yet.
A message is printed as "<number>|<flags>|<address>|<value>"; the collector's calls as "alloc <count> <flags>"
and "free <line> 0"."""
from __future__ import annotations

import pytest

from conftest import (BAD_ARGUMENT, BAD_NUMBER, BLOCK, BUSY, EDGE, FIRST_FREE_NUMBER, MESSAGE_BLOCK_MAX, NO_MESSAGES,
                      OK, UNSUPPORTED, calls, result)

pytestmark = pytest.mark.logic

TREE = "cm4-guest"
NODE = "alias=gpio"             # an interrupt controller of the tree that has no module
LINES = 8
MESSAGE_LINES = 6               # lines 0 to 5 take messages, 6 and 7 are wired
FIRST = FIRST_FREE_NUMBER
ADDRESS = "0x124d534930"
COLLECT = (NODE, f"collector-messages={MESSAGE_LINES}", f"collector={LINES},0")
SETUP = len(COLLECT)


def messages(step: dict[str, str]) -> list[tuple[int, int, str, int]]:
    """The messages a step got: number, flags, address, value."""
    found = []
    while f"message.{len(found)}" in step:
        number, flags, address, value = step[f"message.{len(found)}"].split("|")
        found.append((int(number), int(flags), address, int(value, 16)))
    return found


def message(line: int) -> tuple[int, int, str, int]:
    """What the collector answers for one of its lines, with the library's number."""
    return (FIRST + line, EDGE, ADDRESS, 0x40 + line)


def test_single_messages_come_with_the_library_s_numbers(run):
    steps = run(TREE, *COLLECT, "messages=3,0")
    assert result(steps[SETUP]) == OK
    assert messages(steps[SETUP]) == [message(0), message(1), message(2)]
    assert calls(steps[SETUP]) == ["alloc 3 0"]


def test_a_message_s_line_takes_a_server_like_any_other(run):
    steps = run(TREE, *COLLECT, "messages=2,0", f"add={FIRST + 1},{EDGE},0", "mux=1", f"get={FIRST + 1}")
    assert result(steps[SETUP + 1]) == OK
    assert calls(steps[SETUP + 1]) == [f"startup 1 {EDGE}"]
    assert steps[SETUP + 2]["claimed"] == "yes"
    assert (steps[SETUP + 3]["line"], steps[SETUP + 3]["servers"]) == ("1", "1")


def test_a_block_starts_at_a_multiple_of_its_count(run):
    """One message is taken first, so the block of four cannot start at line 0 and there is none at line 4."""
    steps = run(TREE, *COLLECT, "messages=1,0", f"messages=2,{BLOCK}", f"messages=4,{BLOCK}")
    assert messages(steps[SETUP]) == [message(0)]
    assert messages(steps[SETUP + 1]) == [message(2), message(3)]
    assert result(steps[SETUP + 2]) == NO_MESSAGES


def test_too_many_messages_are_refused_and_none_is_taken(run):
    steps = run(TREE, *COLLECT, f"messages={MESSAGE_LINES + 1},0", f"messages={MESSAGE_LINES},0")
    assert result(steps[SETUP]) == NO_MESSAGES
    assert messages(steps[SETUP + 1]) == [message(line) for line in range(MESSAGE_LINES)]


@pytest.mark.parametrize("request_", ["messages=0,0", f"messages=3,{BLOCK}", "messages=1,2", f"messages=6,{BLOCK}"])
def test_a_request_that_makes_no_sense_never_reaches_the_controller(run, request_):
    """No message, a block that is no power of two, a flag nobody knows."""
    steps = run(TREE, *COLLECT, request_)
    assert (result(steps[SETUP]), calls(steps[SETUP])) == (BAD_ARGUMENT, [])


def test_the_largest_block_is_what_msi_can_ask_for():
    assert MESSAGE_BLOCK_MAX == 32


def test_a_controller_without_messages_says_so(run):
    steps = run(TREE, NODE, f"collector={LINES},0", "messages=1,0", "phandle=1", "messages=1,0")
    assert result(steps[2]) == UNSUPPORTED, "the collector without message lines"
    assert result(steps[4]) == UNSUPPORTED, "the GIC"


def test_a_node_without_a_controller_gives_no_messages(run):
    assert result(run(TREE, NODE, "messages=1,0")[1]) == -9


def test_freed_messages_can_be_had_again(run):
    steps = run(TREE, *COLLECT, "messages=4,0", "free=1,2", "messages=2,0")
    assert (result(steps[SETUP + 1]), calls(steps[SETUP + 1])) == (OK, ["free 1 0", "free 2 0"])
    assert messages(steps[SETUP + 2]) == [message(1), message(2)]


def test_a_message_with_a_server_cannot_be_freed_and_none_of_its_request_is(run):
    steps = run(TREE, *COLLECT, "messages=3,0", f"add={FIRST + 2},{EDGE},0", "free=0,3", f"rem={FIRST + 2},0", "free=0,3")
    assert (result(steps[SETUP + 2]), calls(steps[SETUP + 2])) == (BUSY, [])
    assert (result(steps[SETUP + 4]), calls(steps[SETUP + 4])) == (OK, ["free 0 0", "free 1 0", "free 2 0"])


def test_free_refuses_nothing_and_numbers_that_are_nobody_s(run):
    """The program's kept answer is all zeros before the first request: number 0 is no line of any controller."""
    steps = run(TREE, *COLLECT, "free=0,1", "messages=1,0", "free=0,0", "free=0,2")
    assert result(steps[SETUP]) == BAD_NUMBER
    assert result(steps[SETUP + 2]) == BAD_ARGUMENT
    assert (result(steps[SETUP + 3]), calls(steps[SETUP + 3])) == (BAD_NUMBER, []), "the second is still number 0"


def test_a_controller_that_answers_a_line_it_does_not_have_is_caught(run):
    """The messages it named correctly go back to it, and the caller gets an error."""
    steps = run(TREE, *COLLECT, "collector-strays", "messages=3,0", "messages=6,0")
    assert result(steps[SETUP + 1]) == BAD_NUMBER
    assert calls(steps[SETUP + 1]) == ["alloc 3 0", "free 0 0", "free 1 0"]
    assert result(steps[SETUP + 2]) == OK, "all six are free again"
