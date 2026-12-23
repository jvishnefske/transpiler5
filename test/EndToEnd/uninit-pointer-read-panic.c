// REQUIRES: cargo
// FR-238. THE RUNTIME ORACLE for the uninitialized-pointer refinement.
//
// `char *data; printLine(data);` reads an indeterminate pointer. That is C
// undefined behaviour (C11 6.3.2.1p2, Annex J.2), so `emitrust-cc` used to
// refuse the whole translation unit -- and the refusal was CORRECT, because
// there is no value for `data` that this tree may invent. But refusing costs
// the DEFINED half of the same program, which is what these units pin: the
// UB is refined into a deterministic panic at the offending statement, and
// every path that does not reach that statement must be byte-identical to
// the clang native.
//
// THE UB PATH IS DELIBERATELY NOT BYTE-DIFFED. The native's behaviour there
// is undefined -- the corpus case this comes from ships that vector tagged
// `has_ub: "Program is killed after segmentation fault"` and the harness
// SKIPS it -- so no `diff` can hold it by construction, and the native is
// not run at all. The crate's exact panic text is pinned instead, which is
// the divergence made visible rather than merely asserted.
//
// Every choice is driven by `argc` (1 under lit), never by a literal, so no
// constant fold on either side can hide a miscompile by evaluating the
// choice at compile time.
//
// The sub-units live in Inputs/uninit-pointer-read-panic-<name>.c, one
// translation unit each. Static analysis reports an indeterminate read in
// every C spelling, so each file is a TWIN of its corpus program: `data` is
// initialized there (a null pointer constant, or for the int-pointer unit,
// whose callee dereferences, the address of a stand-in local). The program
// under test is built from the twin by emitrust-ast-probe's
// `uninit-pointer-read-bad` / `-main` mutation, which drops that initializer
// (and the stand-in) in the parsed clang AST -- exactly the tree Sema builds
// for `const char *data;` -- and then runs the changed unit through
// emitrust-cc's own import, lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp). Two guards keep that honest:
//   PARITY  the probe's path prints, for the unchanged twin, byte for byte
//           the crate root `emitrust-cc --emit=rust` prints for it.
//   SHAPE   the mutation changes exactly the declaration of `data`.
// The defined halves are diffed against Inputs/<twin>.expected, the stdout
// of clang's build of the ORIGINAL program; scripts/ast-mutation-expected.py
// regenerates those files from the probe's `--emit=c` print of the changed
// unit, and the ORIG lines below rebuild that native on every run so a stale
// recording fails here.
//
// RUN: emitrust-cc --emit=rust %S/Inputs/uninit-pointer-read-panic-charptr.c -o %t.charptr.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-charptr.c > %t.charptr.twin-probe.rs
// RUN: diff %t.charptr.twin-cc.rs %t.charptr.twin-probe.rs
// RUN: emitrust-ast-probe --shape uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-charptr.c | FileCheck %s --check-prefix=CHARSHAPE
// CHARSHAPE-LABEL: case:
// CHARSHAPE:       function 'bad' 'void (void)'
// CHARSHAPE-NEXT:    CompoundStmt
// CHARSHAPE-NEXT:      DeclStmt 'data' 'const char *'
// CHARSHAPE-NEXT:      CallExpr 'void' prvalue
// CHARSHAPE-LABEL: parsed:
// CHARSHAPE:       function 'bad' 'void (void)'
// CHARSHAPE-NEXT:    CompoundStmt
// CHARSHAPE-NEXT:      DeclStmt 'data' 'const char *'
// CHARSHAPE-NEXT:        ImplicitCastExpr 'const char *' prvalue <NoOp>
//
// Reparse check: each changed unit, printed as C and parsed again by clang, has the
// same tree node for node as the one the mutation built (the builders' check
// against Sema; see EndToEnd.cpp).
// RUN: emitrust-ast-probe --emit=check uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-charptr.c | FileCheck %s --check-prefix=REPARSE
// RUN: emitrust-ast-probe --emit=check uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-intptr.c | FileCheck %s --check-prefix=REPARSE
// RUN: emitrust-ast-probe --emit=check uninit-pointer-read-main %S/Inputs/uninit-pointer-read-panic-guarded.c | FileCheck %s --check-prefix=REPARSE
// RUN: emitrust-ast-probe --emit=check uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-reached.c | FileCheck %s --check-prefix=REPARSE
// RUN: emitrust-ast-probe --emit=check uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-ordered.c | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
//
// 1: the defined half of PUBLIC-Test-Corpus 011_uninit_char_ptr. argc == 1,
//    so `good()` runs and prints; the panic in `bad()` is never reached.
// RUN: emitrust-ast-probe --emit=crate -o %t.charptr.crate --crate-name uninit_charptr uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-charptr.c
// RUN: cargo build --release --offline --manifest-path %t.charptr.crate/Cargo.toml
// RUN: %t.charptr.crate/target/release/uninit_charptr > %t.charptr.rust.out
// RUN: diff %S/Inputs/uninit-pointer-read-panic-charptr.expected %t.charptr.rust.out
// The recording is still the stdout of clang's build of the changed unit:
// RUN: emitrust-ast-probe --emit=c uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-charptr.c > %t.charptr.orig.c
// RUN: clang -std=c11 -w %t.charptr.orig.c -o %t.charptr.native
// RUN: %t.charptr.native > %t.charptr.native.out
// RUN: diff %S/Inputs/uninit-pointer-read-panic-charptr.expected %t.charptr.native.out
//
// 2: the defined half of PUBLIC-Test-Corpus 012_uninit_int_ptr, whose callee
//    DEREFERENCES the pointer, so there is not even a null test to fold.
// RUN: emitrust-cc --emit=rust %S/Inputs/uninit-pointer-read-panic-intptr.c -o %t.intptr.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-intptr.c > %t.intptr.twin-probe.rs
// RUN: diff %t.intptr.twin-cc.rs %t.intptr.twin-probe.rs
// RUN: emitrust-ast-probe --shape uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-intptr.c | FileCheck %s --check-prefix=INTSHAPE
// INTSHAPE-LABEL: case:
// INTSHAPE:       function 'bad' 'void (void)'
// INTSHAPE-NEXT:    CompoundStmt
// INTSHAPE-NEXT:      DeclStmt 'data' 'const int *'
// INTSHAPE-NEXT:      CallExpr 'void' prvalue
// INTSHAPE-LABEL: parsed:
// INTSHAPE:       function 'bad' 'void (void)'
// INTSHAPE-NEXT:    CompoundStmt
// INTSHAPE-NEXT:      DeclStmt 'stand_in' 'int'
// RUN: emitrust-ast-probe --emit=crate -o %t.intptr.crate --crate-name uninit_intptr uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-intptr.c
// RUN: cargo build --release --offline --manifest-path %t.intptr.crate/Cargo.toml
// RUN: %t.intptr.crate/target/release/uninit_intptr > %t.intptr.rust.out
// RUN: diff %S/Inputs/uninit-pointer-read-panic-intptr.expected %t.intptr.rust.out
// RUN: emitrust-ast-probe --emit=c uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-intptr.c > %t.intptr.orig.c
// RUN: clang -std=c11 -w %t.intptr.orig.c -o %t.intptr.native
// RUN: %t.intptr.native > %t.intptr.native.out
// RUN: diff %S/Inputs/uninit-pointer-read-panic-intptr.expected %t.intptr.native.out
//
// 3: the UNREACHABILITY proof. `data` is read under `if (argc >= 2)`, which
//    is false, and the else arm plus everything after it is DEFINED. If the
//    panic had been hoisted to function entry this would abort; instead it
//    byte-diffs. The native is a legitimate oracle here precisely because
//    this execution never performs the indeterminate read.
// RUN: emitrust-cc --emit=rust %S/Inputs/uninit-pointer-read-panic-guarded.c -o %t.guarded.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust uninit-pointer-read-main %S/Inputs/uninit-pointer-read-panic-guarded.c > %t.guarded.twin-probe.rs
// RUN: diff %t.guarded.twin-cc.rs %t.guarded.twin-probe.rs
// RUN: emitrust-ast-probe --emit=crate -o %t.guarded.crate --crate-name uninit_guarded uninit-pointer-read-main %S/Inputs/uninit-pointer-read-panic-guarded.c
// RUN: cargo build --release --offline --manifest-path %t.guarded.crate/Cargo.toml
// RUN: %t.guarded.crate/target/release/uninit_guarded > %t.guarded.rust.out
// RUN: diff %S/Inputs/uninit-pointer-read-panic-guarded.expected %t.guarded.rust.out
// RUN: emitrust-ast-probe --emit=c uninit-pointer-read-main %S/Inputs/uninit-pointer-read-panic-guarded.c > %t.guarded.orig.c
// RUN: clang -std=c11 -w %t.guarded.orig.c -o %t.guarded.native
// RUN: %t.guarded.native > %t.guarded.native.out
// RUN: diff %S/Inputs/uninit-pointer-read-panic-guarded.expected %t.guarded.native.out
//
// 4: the UB path, reached because `argc >= 1` is true. The crate stops
//    loudly, at the offending statement, naming the variable. The native is
//    NOT run and NOT compared: it has no defined answer.
// RUN: emitrust-ast-probe --emit=crate -o %t.reached.crate --crate-name uninit_reached uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-reached.c
// RUN: cargo build --release --offline --manifest-path %t.reached.crate/Cargo.toml
// RUN: not %t.reached.crate/target/release/uninit_reached 2>&1 | FileCheck %s --check-prefix=PANIC
// PANIC: read of uninitialized pointer 'data'
//
// 5: the side effects BEFORE the UB statement still happen, and the ones
//    after it do not. A refinement that swallowed the whole function would
//    lose the first line.
// RUN: emitrust-ast-probe --emit=crate -o %t.ordered.crate --crate-name uninit_ordered uninit-pointer-read-bad %S/Inputs/uninit-pointer-read-panic-ordered.c
// RUN: cargo build --release --offline --manifest-path %t.ordered.crate/Cargo.toml
// RUN: not %t.ordered.crate/target/release/uninit_ordered 2>&1 | FileCheck %s --check-prefix=ORDER
// ORDER: before
// ORDER-NOT: after
// ORDER: read of uninitialized pointer 'data'
