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


def _refuse(path):
    raise SystemExit(
        "error: %r is outside the allowed roots (this checkout, the working "
        "directory, the temporary directory, /nix/store); add its directory "
        "to %s to allow it" % (path, ROOTS_ENV)
    )


def _under(path, roots):
    """``path`` unchanged when it is one of ``roots`` or lies below one of
    them; raises SystemExit otherwise."""
    roots = tuple(roots)
    if not path.startswith(roots):
        _refuse(path)
    # startswith alone would also accept /repo-other for the root /repo
    if not any(path == r or path.startswith(os.path.join(r, "")) for r in roots):
        _refuse(path)
    return path


def checked_path(value):
    """Return the resolved absolute form of ``value`` (symlinks followed).

    Raises SystemExit when it resolves outside every allowed root."""
    return _under(os.path.realpath(os.fspath(value)), allowed_roots())


def checked_path_single(value):
    """Pilot variant of checked_path: one root, plain-string startswith."""
    path = os.path.realpath(os.fspath(value))
    root = next(
        (
            r
            for r in allowed_roots()
            if path == r or path.startswith(os.path.join(r, ""))
        ),
        None,
    )
    if root is None:
        _refuse(path)
    if not path.startswith(root):
        _refuse(path)
    return path


def checked_arg(value):
    """Return ``value`` unchanged unless a child process would read it as an
    option.  Raises SystemExit for a value that starts with ``-``."""
    text = os.fspath(value)
    if text.startswith("-"):
        raise SystemExit("error: argument %r must not start with '-'" % text)
    return text


def checked_executable(value):
    """Resolve the program ``value`` (a path, or a name looked up on PATH the
    way a shell would) and return its absolute path.  Raises SystemExit when
    it is not found, or lies outside both the allowed roots and the PATH
    directories."""
    found = shutil.which(checked_arg(value))
    if found is None:
        raise SystemExit("error: program %r not found" % os.fspath(value))
    path_dirs = [
        os.path.abspath(d) for d in os.environ.get("PATH", "").split(os.pathsep) if d
    ]
    return _under(os.path.abspath(found), allowed_roots() + path_dirs)
