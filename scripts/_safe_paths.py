"""Validation for paths and command arguments that come from the command line.

INTENT.  The evaluators, census scripts and measurement drivers in this repo
take file and directory names from argv and hand them to open(), os.walk()
and subprocess.  A typo, or an agent assembling a command line, must not be
able to point one of them at an arbitrary place on the machine or smuggle an
option into a child process.  Every such value goes through this module
first:

- ``checked_path`` resolves the name (symlinks included) and refuses it
  unless it stays inside an allowed root: this checkout, the current working
  directory, the system temporary directory, the read-only Nix store, or a
  directory listed in ``EMITRUST_PATH_ROOTS`` (``os.pathsep``-separated, for
  out-of-tree corpora such as a TRACTOR checkout).
- ``checked_arg`` refuses a value that a child process would parse as an
  option (a leading ``-``).
- ``checked_executable`` resolves a program name on PATH, then applies both
  checks to the result.

A refusal is a ``SystemExit`` naming the value, so a bad invocation stops
before it touches anything.
"""

import os
import shutil
import tempfile

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
ROOTS_ENV = "EMITRUST_PATH_ROOTS"


def allowed_roots():
    """The resolved directories a command-line path may live under."""
    roots = [REPO_ROOT, os.getcwd(), tempfile.gettempdir(), "/nix/store"]
    roots += [r for r in os.environ.get(ROOTS_ENV, "").split(os.pathsep) if r]
    return [os.path.realpath(r) for r in roots]


def checked_path(value):
    """Return the resolved absolute form of ``value``.

    Raises SystemExit when it resolves outside every allowed root."""
    real = os.path.realpath(os.fspath(value))
    for root in allowed_roots():
        if os.path.commonpath([real, root]) == root:
            return real
    raise SystemExit(
        "error: %r resolves outside the allowed roots (this checkout, the "
        "working directory, the temporary directory, /nix/store); add its "
        "directory to %s to allow it" % (os.fspath(value), ROOTS_ENV)
    )


def checked_arg(value):
    """Return ``value`` unchanged unless a child process would read it as an
    option.  Raises SystemExit for a value that starts with ``-``."""
    text = os.fspath(value)
    if text.startswith("-"):
        raise SystemExit("error: argument %r must not start with '-'" % text)
    return text


def checked_executable(value):
    """Resolve the program ``value`` (a path or a name looked up on PATH) and
    return its validated absolute path.  Raises SystemExit when it cannot be
    found or resolves outside the allowed roots."""
    found = shutil.which(checked_arg(value))
    if found is None:
        raise SystemExit("error: program %r not found" % os.fspath(value))
    return checked_path(found)
