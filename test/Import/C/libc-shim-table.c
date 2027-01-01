// RUN: emitrust-import-c %S/Inputs/libc-shim-table/shims.c | FileCheck %S/Inputs/libc-shim-table.c.checks
// RUN: emitrust-cc --emit=rust %S/Inputs/libc-shim-table/shims.c -o - | FileCheck %S/Inputs/libc-shim-table.c.checks --check-prefix=RUST
// RUN: emitrust-import-c %S/Inputs/libc-shim-table/user-atof.c | FileCheck %S/Inputs/libc-shim-table.c.checks --check-prefix=USERATOF
// RUN: emitrust-cc --emit=rust %S/Inputs/libc-shim-table/fputs-stdout.c -o - | FileCheck %S/Inputs/libc-shim-table.c.checks --check-prefix=FPUTS
// RUN: emitrust-cc --emit=rust %S/Inputs/libc-shim-table/setlocale-c.c -o - | FileCheck %S/Inputs/libc-shim-table.c.checks --check-prefix=LOCALE

// FR-224: the libc SHIM TABLE. What this file pins is that each of these
// system-header functions lowers to SAFE RUST WITH NO BINDING and no
// `unsafe` -- the whole point of the entry is that eleven of the corpus's
// thirteen system-header blockers need no FFI at all -- and that each one
// is intercepted BY NAME AND DEFINITION-LESS ONLY, so a project that
// supplies its own `atof` still gets an ordinary call to its own code
// (the `user-atof.c` split). The behavioural claims are pinned by
// byte-diff in test/EndToEnd/libc-shim-table.c; what lives HERE is the
// SHAPE of the lowering, which is what a refactor would silently change.

// Input file Inputs/libc-shim-table/shims.c.
// The requested helpers are emitted once per module, after all imported
// items, and they are ORDINARY SAFE FUNCTIONS -- no `unsafe`, no
// `extern`, no binding.
// FR-234 rung 2 split the float grammar's ONE copy out into
// `__emitrust_atof_end`, which also answers the consumed length that
// `strtod(s, &e)` needs; `__emitrust_atof` above is now a thin projection
// of its first component. The pair is emitted TOGETHER and in this order
// (the lowering requests both names; the helper table has no dependency
// edges), which this CHECK-NEXT pins -- an emitted `__emitrust_atof`
// without its scan would not compile, and that is the loud direction.
// FR-235: the two forms of C's strtod grammar that Rust cannot reproduce
// STOP LOUDLY inside that helper rather than answering 0.0. The wording is
// the one FR-229 already settled for `scanf %f`, in the same voice, and it
// is pinned here in the FAST tier so a refactor of the helper text cannot
// quietly retire the refusal -- the runtime behaviour itself is byte-diffed
// in test/EndToEnd/libc-atof-loud-stop.c. The whole helper is ONE verbatim
// string, so these are CHECK-SAME on that same line.
// ... and `inf`/`infinity`/`nan` are PARSED, not refused and not dropped:
// IEEE-754 fixes their bits, so the helper returns them directly. They now
// return the value PAIRED with its consumed length (3 for `inf`/`nan`, 8
// for a full `infinity`), which is the only thing rung 2 changed about
// them.


// Input file Inputs/libc-shim-table/user-atof.c.

// Input file Inputs/libc-shim-table/fputs-stdout.c.

// Input file Inputs/libc-shim-table/setlocale-c.c.
