# SPDX-License-Identifier: MPL-2.0
"""
conftest.py - the suite's place in emu68-common's harness (emu68test.plugin:
--install-dir, --build-dir, --run-dir, the report, logic_program, tree_blobs).
README.md says what the suite covers.
"""
from __future__ import annotations

from pathlib import Path

import pytest

TESTS = Path(__file__).resolve().parent
pytest.register_assert_rewrite("emu68test")

from emu68test import plugin  # noqa: E402

plugin.configure(plugin.Suite(name="interrupt.library", component="emu68-interrupt-library", tests_dir=TESTS,
                              ram="RAM:intr"))
pytest_plugins = ["emu68test.plugin"]
