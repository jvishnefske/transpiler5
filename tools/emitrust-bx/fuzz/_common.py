"""Shared set-up for the emitrust_bx atheris targets.

emitrust_bx is a standalone directory, not an installed package; the
targets import it the same way tests/conftest.py does.
"""

import os
import sys

TOOL_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def setup_environment():
    if TOOL_DIR not in sys.path:
        sys.path.insert(0, TOOL_DIR)
    # The parser's nesting bounds keep it well inside the default limit;
    # pin it so a RecursionError means the same thing on every runner.
    sys.setrecursionlimit(1000)
