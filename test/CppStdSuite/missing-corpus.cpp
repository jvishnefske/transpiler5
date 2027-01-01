// RUN: env -u EMITRUST_LLVM_TEST_SUITE not %python %S/run_cppstd_suite.py --emitrust-cc emitrust-cc --candidates %S/candidates.txt --expected-dir %S/expected --manifest %S/expected-pass.txt --workdir %t 2>&1 | FileCheck %s --check-prefix=UNSET
// RUN: env EMITRUST_LLVM_TEST_SUITE= not %python %S/run_cppstd_suite.py --emitrust-cc emitrust-cc --candidates %S/candidates.txt --expected-dir %S/expected --manifest %S/expected-pass.txt --workdir %t 2>&1 | FileCheck %s --check-prefix=UNSET
// RUN: env EMITRUST_LLVM_TEST_SUITE=%t.no-such-corpus not %python %S/run_cppstd_suite.py --emitrust-cc emitrust-cc --candidates %S/candidates.txt --expected-dir %S/expected --manifest %S/expected-pass.txt --workdir %t 2>&1 | FileCheck %s --check-prefix=WRONG
// RUN: env -u EMITRUST_LLVM_TEST_SUITE not %python %S/curate_candidates.py --out %t.candidates.txt 2>&1 | FileCheck %s --check-prefix=CURATE
//
// Pins that the CppStdSuite ledger, and the curation script that feeds it,
// HARD-FAIL naming the variable when the llvm-test-suite corpus is missing
// (FR-244's doctrine: never a lit UNSUPPORTED skip).  The corpus is a pinned
// flake input whose store path the nix dev shell exports as
// EMITRUST_LLVM_TEST_SUITE; an unset, empty, or wrong variable must each be
// an error rather than a ledger that quietly measures nothing.
// This file has a .cpp suffix only so lit discovers it; it contains no C++.
//
// UNSET: error: EMITRUST_LLVM_TEST_SUITE is not set, so the cppstd ledger's corpus cannot be found.
// UNSET-SAME: run under `nix develop`
// WRONG: error: {{.*}}no-such-corpus not found; EMITRUST_LLVM_TEST_SUITE (or --suite) must name the llvm-test-suite flake input's store path
// CURATE: error: EMITRUST_LLVM_TEST_SUITE is not set, so the llvm-test-suite corpus cannot be found.
