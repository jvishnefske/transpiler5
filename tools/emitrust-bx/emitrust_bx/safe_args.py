"""Validation for the paths and the program emitrust-bx takes from its argv.

INTENT.  emitrust-bx reads a source file, writes an output file or crate
directory, and runs clang, all named on its command line.  A typo, or an
agent assembling that command line, must not be able to point it at an
arbitrary place on the machine, run an arbitrary program in clang's place,
or smuggle an option into a child process.  ``cli.main`` passes every such
value through this module before anything touches it:

- ``checked_path`` makes the name absolute and refuses it unless it stays
  inside an allowed root -- this checkout, the current working directory,
  the system temporary directory, the read-only Nix store, or a directory
  listed in ``EMITRUST_PATH_ROOTS`` (``os.pathsep``-separated, for corpora
  kept elsewhere) -- both as spelled and with symlinks resolved.  The
  roots and the variable are the ones scripts/_safe_paths.py uses, so one
  setting covers the whole repo's tooling.
- ``checked_clang`` resolves the clang driver on PATH (or as given), and
  refuses anything that is not a clang driver by name, that a child would
  read as an option, or that lies outside the roots and the PATH
  directories.

A refusal is an ``UnsafeArgument`` naming the value; ``cli.main`` reports it
as an ``error:`` line and exits 1 before reading or writing
anything.  The checked path is returned normalized but not resolved, and
relative when the caller's was, so the name diagnostics show is still the
name the caller gave.
"""

import os
import re
import shutil
import tempfile

ROOTS_ENV = "EMITRUST_PATH_ROOTS"

# tools/emitrust-bx/emitrust_bx/safe_args.py -> the checkout root.
_REPO_ROOT = os.path.dirname(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
)

# `clang`, `clang++`, and their versioned spellings (`clang++-21`).
_CLANG_NAME = re.compile(r"clang(\+\+)?(-\d+(\.\d+)*)?", re.ASCII)


class UnsafeArgument(ValueError):
    """A command-line path or program that emitrust-bx refuses to use."""


def allowed_roots():
    """The directories a command-line path may live under, each both as
    spelled and resolved (a root reached through a symlink stays a root)."""
    roots = [_REPO_ROOT, os.getcwd(), tempfile.gettempdir(), "/nix/store"]
    roots += [r for r in os.environ.get(ROOTS_ENV, "").split(os.pathsep) if r]
    out = []
    for root in roots:
        for form in (os.path.abspath(root), os.path.realpath(root)):
            if form not in out:
                out.append(form)
    return out


def _inside(path, roots):
    """True when ``path`` is one of ``roots`` or lies below one of them."""
    if path in roots:
        return True
    return path.startswith(tuple(os.path.join(root, "") for root in roots))


def checked_path(value):
    """``value`` normalized (relative if it was relative), which must stay
    inside an allowed root both as spelled and with symlinks resolved.
    Raises UnsafeArgument."""
    roots = allowed_roots()
    path = os.path.abspath(os.fspath(value))
    if not _inside(path, roots) or not _inside(os.path.realpath(path), roots):
        raise UnsafeArgument(
            "%r is outside the allowed roots (this checkout, the working "
            "directory, the temporary directory, /nix/store); add its "
            "directory to %s to allow it" % (os.fspath(value), ROOTS_ENV)
        )
    if os.path.isabs(os.fspath(value)):
        return path
    return os.path.relpath(path)


def checked_clang(value):
    """The absolute path of the clang driver ``value`` names (a path, or a
    name looked up on PATH).  Raises UnsafeArgument unless it is a clang
    driver by name, does not start with ``-``, exists, and lies inside the
    allowed roots or a PATH directory."""
    text = os.fspath(value)
    if text.startswith("-"):
        raise UnsafeArgument("--clang %r must not start with '-'" % text)
    if not _CLANG_NAME.fullmatch(os.path.basename(text)):
        raise UnsafeArgument(
            "--clang %r is not a clang driver (clang, clang++, clang++-N)" % text
        )
    found = shutil.which(text)
    if found is None:
        raise UnsafeArgument("--clang %r: program not found" % text)
    program = os.path.abspath(found)
    path_dirs = [
        os.path.abspath(d) for d in os.environ.get("PATH", "").split(os.pathsep) if d
    ]
    if not (_inside(program, allowed_roots()) or os.path.dirname(program) in path_dirs):
        raise UnsafeArgument(
            "--clang %r resolves to %r, outside the allowed roots and PATH"
            % (text, program)
        )
    return program
