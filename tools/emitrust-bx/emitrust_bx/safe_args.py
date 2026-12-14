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
  read as an option, or that does not sit directly in a PATH directory.
  The program it returns is rebuilt from that PATH directory and a name
  from the fixed driver list, so what runs is always one of those drivers.

A refusal is an ``UnsafeArgument`` naming the value; ``cli.main`` reports it
as an ``error:`` line and exits 1 before reading or writing
anything.  The checked path is returned normalized but not resolved, and
relative when the caller's was, so the name diagnostics show is still the
name the caller gave.
"""

import os
import shutil
import tempfile

ROOTS_ENV = "EMITRUST_PATH_ROOTS"

# tools/emitrust-bx/emitrust_bx/safe_args.py -> the checkout root.
_REPO_ROOT = os.path.dirname(
    os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
)

# `clang`, `clang++`, and their versioned spellings (`clang++-21`).
_CLANG_DRIVERS = tuple(
    driver + suffix
    for driver in ("clang", "clang++")
    for suffix in ("",) + tuple("-%d" % major for major in range(3, 1000))
)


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


def _under(path, roots, refusal):
    """``path`` (absolute and normalized) unchanged when it is one of
    ``roots`` or lies below one of them; raises UnsafeArgument(``refusal``)
    otherwise.  The check is the prefix test written out where the value is
    returned, so the containment holds for exactly the value the caller
    goes on to use."""
    roots = tuple(roots)
    if not path.startswith(roots):
        raise UnsafeArgument(refusal)
    # startswith alone would also accept /repo-other for the root /repo
    if not any(path == r or path.startswith(os.path.join(r, "")) for r in roots):
        raise UnsafeArgument(refusal)
    return path


def checked_path(value):
    """``value`` normalized (relative if it was relative), which must stay
    inside an allowed root both as spelled and with symlinks resolved.
    Raises UnsafeArgument."""
    roots = allowed_roots()
    text = os.fspath(value)
    refusal = (
        "%r is outside the allowed roots (this checkout, the working "
        "directory, the temporary directory, /nix/store); add its "
        "directory to %s to allow it" % (text, ROOTS_ENV)
    )
    _under(os.path.realpath(text), roots, refusal)
    path = _under(os.path.abspath(text), roots, refusal)
    if os.path.isabs(text):
        return path
    return os.path.relpath(path)


def _driver_named(name):
    """The entry of the fixed driver list equal to ``name``, or None."""
    for driver in _CLANG_DRIVERS:
        if driver == name:
            return driver
    return None


def _path_dirs():
    return [
        os.path.abspath(d) for d in os.environ.get("PATH", "").split(os.pathsep) if d
    ]


def checked_clang(value):
    """The absolute path of the clang driver ``value`` names (a path, or a
    name looked up on PATH).  Raises UnsafeArgument unless it is a clang
    driver by name, does not start with ``-``, exists, and sits directly in
    a PATH directory.  The result is built from that PATH directory and the
    driver list's own spelling of the name, not from ``value``."""
    text = os.fspath(value)
    if text.startswith("-"):
        raise UnsafeArgument("--clang %r must not start with '-'" % text)
    name = _driver_named(os.path.basename(text))
    if name is None:
        raise UnsafeArgument(
            "--clang %r is not a clang driver (clang, clang++, clang++-N)" % text
        )
    found = shutil.which(text)
    if found is None:
        raise UnsafeArgument("--clang %r: program not found" % text)
    program = os.path.abspath(found)
    for directory in _path_dirs():
        candidate = os.path.join(directory, name)
        if candidate == program:
            return candidate
    raise UnsafeArgument(
        "--clang %r resolves to %r, which is not directly in a PATH "
        "directory; put its directory on PATH" % (text, program)
    )
