"""Loads a script from scripts/ as a module for the tests in this directory.

The scripts are command-line tools, not a package, and most of their file
names have hyphens, so they are loaded by path. scripts/ goes on sys.path
first because the scripts import their shared helper (_safe_paths) by name,
exactly as they do when run from the command line.
"""

import importlib.util
import os
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SCRIPTS = os.path.join(REPO, "scripts")
if SCRIPTS not in sys.path:
    sys.path.insert(0, SCRIPTS)


def load(filename):
    """The module for scripts/<filename>, executed once per call."""
    name = os.path.splitext(filename)[0].replace("-", "_")
    spec = importlib.util.spec_from_file_location(name, os.path.join(SCRIPTS, filename))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod
