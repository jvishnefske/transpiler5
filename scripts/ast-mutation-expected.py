#!/usr/bin/env python3
"""Regenerate the recorded stdout of EndToEnd programs built by AST mutation.

Some test/EndToEnd byte-diff tests hang on a construct static analysis
reports in every C spelling, so the repo keeps only a Sonar-clean twin of
the program and an emitrust-ast-probe mutation case that changes the parsed
twin into the original (tools/emitrust-ast-probe/EndToEndCases.cpp). The
test diffs the crate's stdout against an `.expected` file next to the twin.

This script is how those files are made, and the only way: for every entry
it prints the CHANGED unit back as C (`emitrust-ast-probe --emit=c`), builds
that program with clang exactly as the old test RUN lines built the native,
runs it with no arguments (argc == 1, as under lit) and writes its stdout.
The original program never exists as a file in the repo; it is held as the
twin plus the mutation.

    python3 scripts/ast-mutation-expected.py [--probe build/tools/emitrust-ast-probe] [--check]

--check compares instead of writing and exits non-zero on any difference.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
E2E = ROOT / "test" / "EndToEnd" / "Inputs"

# (mutation case, twin input relative to test/EndToEnd/Inputs, clang flags)
ENTRIES: list[tuple[str, str, list[str]]] = [
    ("uninit-pointer-read-bad", "uninit-pointer-read-panic-charptr.c", ["-std=c11", "-w"]),
    ("uninit-pointer-read-bad", "uninit-pointer-read-panic-intptr.c", ["-std=c11", "-w"]),
    ("uninit-pointer-read-main", "uninit-pointer-read-panic-guarded.c", ["-std=c11", "-w"]),
]


def expected_path(twin: Path) -> Path:
    return twin.with_suffix(".expected")


def native_stdout(probe: str, case: str, twin: Path, flags: list[str], scratch: Path) -> bytes:
    source = scratch / (twin.stem + ".orig.c")
    binary = scratch / (twin.stem + ".native")
    printed = subprocess.run(
        [probe, "--emit=c", case, str(twin)], check=True, capture_output=True
    ).stdout
    source.write_bytes(printed)
    subprocess.run(["clang", *flags, str(source), "-o", str(binary)], check=True)
    return subprocess.run([str(binary)], check=True, capture_output=True).stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--probe", default=str(ROOT / "build" / "tools" / "emitrust-ast-probe"))
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    stale = 0
    with tempfile.TemporaryDirectory() as tmp:
        for case, name, flags in ENTRIES:
            twin = E2E / name
            out = native_stdout(args.probe, case, twin, flags, Path(tmp))
            target = expected_path(twin)
            if args.check:
                if not target.exists() or target.read_bytes() != out:
                    print(f"stale: {target.relative_to(ROOT)}", file=sys.stderr)
                    stale += 1
                continue
            target.write_bytes(out)
            print(f"wrote {target.relative_to(ROOT)} ({len(out)} bytes)")
    return 1 if stale else 0


if __name__ == "__main__":
    sys.exit(main())
