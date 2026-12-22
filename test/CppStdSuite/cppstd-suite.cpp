// REQUIRES: cargo
// RUN: %python %S/run_cppstd_suite.py --emitrust-cc emitrust-cc --candidates %S/candidates.txt --expected-dir %S/expected --manifest %S/expected-pass.txt --known-miscompiles %S/known-miscompiles.txt --workdir %t
//
// Standard-C++ conformance ledger over the llvm-test-suite corpus
// (FR-244).  This file has a .cpp suffix only so lit discovers it
// (test/lit.cfg.py sets config.suffixes = [".mlir", ".c", ".cpp"]); it
// contains no C++ code.  The real work is run_cppstd_suite.py (a thin
// wrapper over test/harness/ledger_runner.py), which runs every
// candidates.txt entry through emitrust-cc --emit=crate --build and
// enforces the expected-pass.txt ledger.  The corpus is CURATED, never
// globbed: candidates.txt lists the llvm-test-suite programs
// that fit the ledger contract (bare main, no stdin, exit 0,
// deterministic byte-exact stdout), selected reproducibly by
// curate_candidates.py.
//
// Corpus location: llvm-test-suite is a pinned flake input (flake.nix /
// flake.lock), not a checkout in this tree.  The nix dev shell exports its
// store path as EMITRUST_LLVM_TEST_SUITE, test/lit.cfg.py forwards that
// into lit's child environment, and the runner reads it when --suite is
// omitted.  A missing corpus (variable unset, or naming no directory) is a
// HARD FAIL naming the variable, the same doctrine as CTestSuite: a lit
// UNSUPPORTED-skip would silently drop the whole ledger while the gate
// stayed green, which is exactly the hole the two-way ratchet exists to
// close.  Run the suite under `nix develop`; every worktree shares the one
// store path, so there is no per-worktree checkout cost.
//
// Tool resolution: lit's ToolSubst (registered for "emitrust-cc" in
// test/lit.cfg.py) rewrites the bare token `emitrust-cc` after
// --emitrust-cc above to the absolute path of the built tool; the flag
// name `--emitrust-cc` itself is NOT rewritten because ToolSubst skips
// matches whose preceding character is '-'.  As a fallback for manual
// invocation, the script also resolves a bare name via shutil.which.
//
// Outcome model: most corpus entries are UNSUPPORTED (beyond the
// supported C++17 subset -- the UNSUPPORTED count IS the frontier
// measurement); tests in expected-pass.txt must PASS; any successfully
// transpiled test with wrong runtime behavior is a MISCOMPILE and fails
// the run unless explicitly quarantined in known-miscompiles.txt, and a
// new quarantine entry requires a defect FR in the same commit.
// Day-one ledger (2026-09-11, corpus pin 4b2c892865cb): 65 candidates,
// 11 PASS, 0 MISCOMPILE, 54 UNSUPPORTED.
//
// After extending the transpiler, ratchet the ledger with:
//   python3 test/CppStdSuite/run_cppstd_suite.py --emitrust-cc build/tools/emitrust-cc \
//     --suite "$EMITRUST_LLVM_TEST_SUITE" --candidates test/CppStdSuite/candidates.txt \
//     --expected-dir test/CppStdSuite/expected --manifest test/CppStdSuite/expected-pass.txt \
//     --workdir /tmp/cppstd-work --update
//
// PIN-ADVANCE PROCEDURE (moving the corpus SHA), all in ONE commit:
//   1. change the llvm-test-suite input's rev in flake.nix and relock just
//      that input (nix flake lock --update-input llvm-test-suite), then
//      re-enter `nix develop` so EMITRUST_LLVM_TEST_SUITE names the new
//      store path;
//   2. re-run the curation, which rewrites candidates.txt AND expected/:
//        nix develop -c python3 test/CppStdSuite/curate_candidates.py \
//          --emit-expected test/CppStdSuite/expected
//      (delete test/CppStdSuite/expected/ first so removed programs do
//      not leave stale .expected files behind);
//   3. re-run the ledger with --update as above;
//   4. commit flake.nix, flake.lock, candidates.txt, expected/, and expected-pass.txt
//      together, recording the counts in the FR that motivated the bump.
