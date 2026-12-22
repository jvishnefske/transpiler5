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
E2E = ROOT / "test" / "EndToEnd"
C11 = ["-std=c11", "-w"]

# (mutation case, twin relative to test/EndToEnd, recording relative to
# test/EndToEnd, clang flags of the old native RUN line[, stdin of the
# recorded run])
ENTRIES: list[tuple] = [
    (
        "uninit-pointer-read-bad",
        "Inputs/uninit-pointer-read-panic-charptr.c",
        "Inputs/uninit-pointer-read-panic-charptr.expected",
        C11,
    ),
    (
        "uninit-pointer-read-bad",
        "Inputs/uninit-pointer-read-panic-intptr.c",
        "Inputs/uninit-pointer-read-panic-intptr.expected",
        C11,
    ),
    (
        "uninit-pointer-read-main",
        "Inputs/uninit-pointer-read-panic-guarded.c",
        "Inputs/uninit-pointer-read-panic-guarded.expected",
        C11,
    ),
    (
        "goto-ladders",
        "goto-ladder-chain.c",
        "Inputs/goto-ladder-chain.expected",
        ["-std=c11"],
    ),
    (
        "dispatch-chains",
        "switch-dispatch-chain.c",
        "Inputs/switch-dispatch-chain.expected",
        ["-std=c11", "-Werror=implicit-fallthrough"],
    ),
    (
        "shadowed-loop-locals",
        "label-hoist-reinit.c",
        "Inputs/label-hoist-reinit.expected",
        ["-std=c11"],
    ),
    (
        "mutable-print-hex",
        "byte-view-scalar.c",
        "Inputs/byte-view-scalar.expected",
        ["-std=c11"],
    ),
    (
        "mutable-print-hex",
        "byte-view-aggregate.c",
        "Inputs/byte-view-aggregate.expected",
        ["-std=c11"],
    ),
    (
        "mutable-array-domain-views",
        "byte-view-array-domain.c",
        "Inputs/byte-view-array-domain.expected",
        ["-std=c11"],
    ),
    (
        "mutable-bundle-predicate",
        "borrow-bundle-scalarize.c",
        "Inputs/borrow-bundle-scalarize.expected",
        ["-std=c11"],
    ),
    (
        "mutable-peek2",
        "cursor-region-demand-mut-literal.c",
        "Inputs/cursor-region-demand-mut-literal.expected",
        ["-std=c11", "-w"],
    ),
    (
        "mutable-peek2",
        "cursor-region-demand-mut-param.c",
        "Inputs/cursor-region-demand-mut-param.expected",
        ["-std=c11", "-w"],
    ),
    (
        "mutable-sink",
        "deferred-mut-slice-index.c",
        "Inputs/deferred-mut-slice-index.expected",
        ["-std=c11"],
    ),
    (
        "mutable-forwarded-cursor",
        "scalar-out-param-forward.c",
        "Inputs/scalar-out-param-forward.expected",
        ["-std=c11"],
    ),
    ("qualifiers-program", "qualifiers.c", "Inputs/qualifiers.expected", ["-std=c11"]),
    (
        "static-array-params",
        "array-params.c",
        "Inputs/array-params.expected",
        ["-std=c11"],
    ),
    (
        "decay-holder",
        "fnptr-void-local.c",
        "Inputs/fnptr-void-local.expected",
        ["-std=c11"],
    ),
    ("nested-ternary", "value-exprs.c", "Inputs/value-exprs.expected", ["-std=c11"]),
    (
        "const-param-cursor",
        "param-cursor-return.c",
        "Inputs/param-cursor-return.expected",
        ["-std=c11", "-w"],
    ),
    (
        "assign-in-condition",
        "strchr-cursor-walk.c",
        "Inputs/strchr-cursor-walk.expected",
        ["-std=c11", "-w"],
        b"Aasdfaxxaasdxf",
    ),
    (
        "implicit-bool-arithmetic",
        "bool-to-floating.c",
        "Inputs/bool-to-floating.expected",
        ["-std=c11"],
    ),
    (
        "deref-literal",
        "compound-literals.c",
        "Inputs/compound-literals.expected",
        ["-std=c11"],
    ),
    (
        "dispatch-shapes",
        "switch-dispatch.c",
        "Inputs/switch-dispatch.expected",
        ["-std=c11", "-Werror=implicit-fallthrough"],
    ),
    (
        "dead-binding-duff",
        "dead-binding-impure-rhs.c",
        "Inputs/dead-binding-impure-rhs.expected",
        ["-std=c11", "-Werror=implicit-fallthrough"],
    ),
    (
        "shadowed-derived-members",
        "cpp-upcast-pointer.cpp",
        "Inputs/cpp-upcast-pointer.expected",
        ["-std=c++23"],
    ),
    (
        "hidden-der-tag",
        "cpp-devirt-base-pointer.cpp",
        "Inputs/cpp-devirt-base-pointer.expected",
        ["-std=c++23"],
    ),
    (
        "scale-chain",
        "switch-fallthrough-ladder-scale.c",
        "Inputs/switch-fallthrough-ladder-scale.expected",
        ["-std=c11", "-Werror=implicit-fallthrough"],
    ),
    (
        "ladder-defaults",
        "switch-fallthrough-ladder.c",
        "Inputs/switch-fallthrough-ladder.expected",
        ["-std=c11", "-Werror=implicit-fallthrough"],
    ),
    ("goto-shapes", "goto.c", "Inputs/goto.expected", ["-std=c11"]),
    ("stmt-expr-goto", "stmt-expr.c", "Inputs/stmt-expr.expected", ["-std=c11", "-w"]),
    (
        "namespace-enums",
        "cpp-namespace-enums.cpp",
        "Inputs/cpp-namespace-enums.expected",
        ["-std=c++23"],
    ),
    (
        "branchy-mode",
        "cpp-enum-branchy.cpp",
        "Inputs/cpp-enum-branchy.expected",
        ["-std=c++23"],
    ),
    (
        "narrow-enums",
        "cpp-enum-narrow-underlying.cpp",
        "Inputs/cpp-enum-narrow-underlying.expected",
        ["-std=c++23"],
    ),
    (
        "unscoped-u32",
        "cpp-enum-u32-fixed-underlying.cpp",
        "Inputs/cpp-enum-u32-fixed-underlying.expected",
        ["-std=c++23"],
    ),
]


def native_stdout(
    probe: str,
    case: str,
    twin: Path,
    flags: list[str],
    scratch: Path,
    stdin: bytes = b"",
) -> bytes:
    source = scratch / (twin.stem + ".orig" + twin.suffix)
    binary = scratch / (twin.stem + ".native")
    printed = subprocess.run(
        [probe, "--emit=c", case, str(twin)], check=True, capture_output=True
    ).stdout
    source.write_bytes(printed)
    compiler = "clang++" if twin.suffix == ".cpp" else "clang"
    subprocess.run([compiler, *flags, str(source), "-o", str(binary)], check=True)
    return subprocess.run(
        [str(binary)], check=True, capture_output=True, input=stdin
    ).stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--probe", default=str(ROOT / "build" / "tools" / "emitrust-ast-probe")
    )
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    stale = 0
    with tempfile.TemporaryDirectory() as tmp:
        for case, twin_name, recording, flags, *stdin in ENTRIES:
            twin = E2E / twin_name
            out = native_stdout(args.probe, case, twin, flags, Path(tmp), *stdin)
            target = E2E / recording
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
