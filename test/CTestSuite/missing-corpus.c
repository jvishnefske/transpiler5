// RUN: env -u EMITRUST_C_TESTSUITE not %python %S/run_c_testsuite.py --emitrust-cc emitrust-cc --manifest %S/expected-pass.txt --workdir %t 2>&1 | FileCheck %s --check-prefix=UNSET
// RUN: env EMITRUST_C_TESTSUITE= not %python %S/run_c_testsuite.py --emitrust-cc emitrust-cc --manifest %S/expected-pass.txt --workdir %t 2>&1 | FileCheck %s --check-prefix=UNSET
// RUN: env EMITRUST_C_TESTSUITE=%t.no-such-corpus not %python %S/run_c_testsuite.py --emitrust-cc emitrust-cc --manifest %S/expected-pass.txt --workdir %t 2>&1 | FileCheck %s --check-prefix=WRONG
//
// Pins that the c-testsuite ledger HARD-FAILS, naming the variable, when its
// corpus is missing.  The corpus is a pinned flake input whose store path the
// nix dev shell exports as EMITRUST_C_TESTSUITE (c-testsuite.c reads it via
// lit's forwarded environment).  A runner that skipped, or that passed with
// zero tests, would drop the whole two-way ratchet while the gate stayed
// green, so an unset, empty, or wrong variable must each be an error.
// This file has a .c suffix only so lit discovers it; it contains no C code.
//
// UNSET: error: EMITRUST_C_TESTSUITE is not set, so the c-testsuite ledger's corpus cannot be found.
// UNSET-SAME: run under `nix develop`
// WRONG: error: {{.*}}no-such-corpus{{/|\\}}tests{{/|\\}}single-exec not found; EMITRUST_C_TESTSUITE (or --suite) must name the c-testsuite flake input's store path
