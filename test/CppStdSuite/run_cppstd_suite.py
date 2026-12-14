#!/usr/bin/env python3
"""Conformance-ledger runner for the llvm-test-suite standard-C++ corpus.

Runs every candidates.txt entry (suite-relative paths into the pinned
llvm-test-suite flake input, whose store path the dev shell exports as
``$EMITRUST_LLVM_TEST_SUITE``; curated by curate_candidates.py)
through ``emitrust-cc --emit=crate --build`` and classifies each as
PASS/MISCOMPILE/UNSUPPORTED against the expected-pass.txt two-way
ratchet.  Reference stdout lives under expected/<relpath>.expected,
generated once per corpus pin from the pinned dev-shell clang++
(NOT llvm-test-suite's *.reference_output; see curate_candidates.py).

The runner body is test/harness/ledger_runner.py (FR-243); this wrapper
pins the CppStdSuite parameterization.  See cppstd-suite.cpp for the
outcome model and the pin-advance procedure.
"""

import os
import sys

sys.path.insert(
    0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "harness")
)

from ledger_runner import SuiteSpec, main  # noqa: E402

SPEC = SuiteSpec(
    name="cppstd",
    description=__doc__,
    source_suffix=".cpp",
    suite_subdir=(),
    uses_candidates=True,
    uses_expected_dir=True,
    suite_help="Root of the llvm-test-suite corpus.",
    missing_suite_hint=(
        "error: %s not found; EMITRUST_LLVM_TEST_SUITE (or --suite) must name"
        " the llvm-test-suite flake input's store path -- run under"
        " `nix develop`"
    ),
    manifest_header=(
        "# CppStdSuite conformance ledger for emitrust-cc over the pinned\n"
        "# llvm-test-suite flake input (candidates.txt is the corpus).\n"
        "# One passing suite-relative path per line.  Regenerated via:\n"
        "#   run_cppstd_suite.py ... --update\n"
        "# Advance ONLY together with the corpus pin procedure in\n"
        "# cppstd-suite.cpp (re-curate, regenerate expected/, re---update).\n"
    ),
    suite_env="EMITRUST_LLVM_TEST_SUITE",
)

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:], SPEC))
