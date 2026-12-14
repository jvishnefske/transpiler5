#!/usr/bin/env python3
"""Locate the external conformance corpora the paper harnesses measure.

c-testsuite is a pinned flake input, not a checkout in this tree: the nix
dev shell exports its store path as ``EMITRUST_C_TESTSUITE``.  Resolving it
here, and hard-failing when it is unset, keeps a harness run outside the
dev shell from silently measuring a corpus of zero c-testsuite programs
under the same "c-testsuite" label.
"""

import os
from pathlib import Path

C_TESTSUITE_ENV = "EMITRUST_C_TESTSUITE"


def c_testsuite_single_exec():
    """Return the c-testsuite ``tests/single-exec`` directory as a Path."""
    root = os.environ.get(C_TESTSUITE_ENV, "")
    if not root:
        raise SystemExit(
            "error: %s is not set; c-testsuite is a pinned flake input --"
            " run under `nix develop` (flake.nix exports it)" % C_TESTSUITE_ENV
        )
    single_exec = Path(root) / "tests" / "single-exec"
    if not single_exec.is_dir():
        raise SystemExit(
            "error: %s=%s has no tests/single-exec; it must name the"
            " c-testsuite flake input's store path" % (C_TESTSUITE_ENV, root)
        )
    return single_exec
