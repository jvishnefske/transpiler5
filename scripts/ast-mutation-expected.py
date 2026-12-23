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

    python3 scripts/ast-mutation-expected.py [--check]

It runs the probe of the repo's own build (build/tools/emitrust-ast-probe).
--check compares instead of writing and exits non-zero on any difference.
"""

from __future__ import annotations

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
E2E = ROOT / "test" / "EndToEnd"
PROBE = ROOT / "build" / "tools" / "emitrust-ast-probe"
STD_C11 = "-std=c11"
STD_CXX23 = "-std=c++23"
C11 = [STD_C11, "-w"]
C11_PLAIN = [STD_C11]
C11_FALLTHROUGH = [STD_C11, "-Werror=implicit-fallthrough"]
CXX23 = [STD_CXX23]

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
        C11_PLAIN,
    ),
    (
        "dispatch-chains",
        "switch-dispatch-chain.c",
        "Inputs/switch-dispatch-chain.expected",
        C11_FALLTHROUGH,
    ),
    (
        "shadowed-loop-locals",
        "label-hoist-reinit.c",
        "Inputs/label-hoist-reinit.expected",
        C11_PLAIN,
    ),
    (
        "mutable-print-hex",
        "byte-view-scalar.c",
        "Inputs/byte-view-scalar.expected",
        C11_PLAIN,
    ),
    (
        "mutable-print-hex",
        "byte-view-aggregate.c",
        "Inputs/byte-view-aggregate.expected",
        C11_PLAIN,
    ),
    (
        "mutable-array-domain-views",
        "byte-view-array-domain.c",
        "Inputs/byte-view-array-domain.expected",
        C11_PLAIN,
    ),
    (
        "mutable-bundle-predicate",
        "borrow-bundle-scalarize.c",
        "Inputs/borrow-bundle-scalarize.expected",
        C11_PLAIN,
    ),
    (
        "mutable-peek2",
        "cursor-region-demand-mut-literal.c",
        "Inputs/cursor-region-demand-mut-literal.expected",
        C11,
    ),
    (
        "mutable-peek2",
        "cursor-region-demand-mut-param.c",
        "Inputs/cursor-region-demand-mut-param.expected",
        C11,
    ),
    (
        "mutable-sink",
        "deferred-mut-slice-index.c",
        "Inputs/deferred-mut-slice-index.expected",
        C11_PLAIN,
    ),
    (
        "mutable-forwarded-cursor",
        "scalar-out-param-forward.c",
        "Inputs/scalar-out-param-forward.expected",
        C11_PLAIN,
    ),
    ("qualifiers-program", "qualifiers.c", "Inputs/qualifiers.expected", C11_PLAIN),
    (
        "static-array-params",
        "array-params.c",
        "Inputs/array-params.expected",
        C11_PLAIN,
    ),
    (
        "decay-holder",
        "fnptr-void-local.c",
        "Inputs/fnptr-void-local.expected",
        C11_PLAIN,
    ),
    ("nested-ternary", "value-exprs.c", "Inputs/value-exprs.expected", C11_PLAIN),
    (
        "const-param-cursor",
        "param-cursor-return.c",
        "Inputs/param-cursor-return.expected",
        C11,
    ),
    (
        "assign-in-condition",
        "strchr-cursor-walk.c",
        "Inputs/strchr-cursor-walk.expected",
        C11,
        b"Aasdfaxxaasdxf",
    ),
    (
        "implicit-bool-arithmetic",
        "bool-to-floating.c",
        "Inputs/bool-to-floating.expected",
        C11_PLAIN,
    ),
    (
        "deref-literal",
        "compound-literals.c",
        "Inputs/compound-literals.expected",
        C11_PLAIN,
    ),
    (
        "dispatch-shapes",
        "switch-dispatch.c",
        "Inputs/switch-dispatch.expected",
        C11_FALLTHROUGH,
    ),
    (
        "dead-binding-duff",
        "dead-binding-impure-rhs.c",
        "Inputs/dead-binding-impure-rhs.expected",
        C11_FALLTHROUGH,
    ),
    (
        "shadowed-derived-members",
        "cpp-upcast-pointer.cpp",
        "Inputs/cpp-upcast-pointer.expected",
        CXX23,
    ),
    (
        "hidden-der-tag",
        "cpp-devirt-base-pointer.cpp",
        "Inputs/cpp-devirt-base-pointer.expected",
        CXX23,
    ),
    (
        "scale-chain",
        "switch-fallthrough-ladder-scale.c",
        "Inputs/switch-fallthrough-ladder-scale.expected",
        C11_FALLTHROUGH,
    ),
    (
        "ladder-defaults",
        "switch-fallthrough-ladder.c",
        "Inputs/switch-fallthrough-ladder.expected",
        C11_FALLTHROUGH,
    ),
    ("goto-shapes", "goto.c", "Inputs/goto.expected", C11_PLAIN),
    ("stmt-expr-goto", "stmt-expr.c", "Inputs/stmt-expr.expected", C11),
    (
        "namespace-enums",
        "cpp-namespace-enums.cpp",
        "Inputs/cpp-namespace-enums.expected",
        CXX23,
    ),
    (
        "branchy-mode",
        "cpp-enum-branchy.cpp",
        "Inputs/cpp-enum-branchy.expected",
        CXX23,
    ),
    (
        "narrow-enums",
        "cpp-enum-narrow-underlying.cpp",
        "Inputs/cpp-enum-narrow-underlying.expected",
        CXX23,
    ),
    (
        "unscoped-u32",
        "cpp-enum-u32-fixed-underlying.cpp",
        "Inputs/cpp-enum-u32-fixed-underlying.expected",
        CXX23,
    ),
    (
        "globals",
        "cpp-method-global.cpp",
        "Inputs/cpp-method-global.expected",
        CXX23,
    ),
    (
        "globals",
        "cpp-method-global-arm.cpp",
        "Inputs/cpp-method-global-arm.expected",
        CXX23,
    ),
    (
        "globals",
        "cpp-copy-ctor.cpp",
        "Inputs/cpp-copy-ctor.expected",
        CXX23,
    ),
    (
        "globals",
        "cpp-iostream.cpp",
        "Inputs/cpp-iostream.expected",
        CXX23,
    ),
    (
        "globals",
        "cpp-namespace-camelcase.cpp",
        "Inputs/cpp-namespace-camelcase.expected",
        CXX23,
    ),
    (
        "globals",
        "cpp-struct-pointer-methods.cpp",
        "Inputs/cpp-struct-pointer-methods.expected",
        CXX23,
    ),
    (
        "variadic",
        "actor-lift-variadic.c",
        "Inputs/actor-lift-variadic.expected",
        C11_PLAIN,
    ),
    (
        "variadic",
        "printf-user-defined.c",
        "Inputs/printf-user-defined.expected",
        C11,
    ),
    (
        "variadic",
        "range-for-va-arg.c",
        "Inputs/range-for-va-arg.expected",
        C11_PLAIN,
    ),
    (
        "variadic",
        "varargs-def.c",
        "Inputs/varargs-def.expected",
        C11,
    ),
    (
        "variadic",
        "varargs-fold-clone-names.c",
        "Inputs/varargs-fold-clone-names.expected",
        [],
    ),
    (
        "variadic",
        "varargs-monomorph.c",
        "Inputs/varargs-monomorph.expected",
        C11,
    ),
    (
        "globals",
        "cpp-namespace-modules.cpp",
        "Inputs/cpp-namespace-modules.expected",
        CXX23,
    ),
]


def native_stdout(
    case: str,
    twin: Path,
    flags: list[str],
    scratch: Path,
    stdin: bytes = b"",
) -> bytes:
    source = scratch / (twin.stem + ".orig" + twin.suffix)
    binary = scratch / (twin.stem + ".native")
    printed = subprocess.run(
        [str(PROBE), "--emit=c", case, str(twin)], check=True, capture_output=True
    ).stdout
    source.write_bytes(printed)
    compiler = "clang++" if twin.suffix == ".cpp" else "clang"
    # lit's curated child environment does not carry the nix dev shell's
    # NIX_HARDENING_ENABLE, so the compiler wrapper adds no hardening flags
    # there (fortify's -O2 among them, which lets clang rewrite a user
    # `printf` into `puts`). Build the recording the way the test builds it.
    env = {k: v for k, v in os.environ.items() if k != "NIX_HARDENING_ENABLE"}
    subprocess.run(
        [compiler, *flags, str(source), "-o", str(binary)], check=True, env=env
    )
    return subprocess.run(
        [str(binary)], check=True, capture_output=True, input=stdin
    ).stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if not PROBE.is_file():
        print(f"error: build {PROBE.relative_to(ROOT)} first", file=sys.stderr)
        return 2
    stale = 0
    with tempfile.TemporaryDirectory() as tmp:
        for case, twin_name, recording, flags, *stdin in ENTRIES:
            twin = E2E / twin_name
            out = native_stdout(case, twin, flags, Path(tmp), *stdin)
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
