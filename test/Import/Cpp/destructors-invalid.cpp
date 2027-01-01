// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/no-body.cpp 2>&1 | FileCheck %s --check-prefix=NOBODY
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/union-dtor.cpp 2>&1 | FileCheck %s --check-prefix=UNIONDTOR
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/dtor-name-clash.cpp 2>&1 | FileCheck %s --check-prefix=DTORCLASH
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-member.cpp 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not emitrust-ast-probe local-arrays %S/Inputs/destructors-invalid/drop-member-array.cpp 2>&1 | FileCheck %s --check-prefix=MEMBERARRAY
// RUN: emitrust-ast-probe --emit=check local-arrays %S/Inputs/destructors-invalid/drop-member-array.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-ast-probe local-arrays %S/Inputs/destructors-invalid/drop-array.cpp 2>&1 | FileCheck %s --check-prefix=ARRAY
// RUN: emitrust-ast-probe --emit=check local-arrays %S/Inputs/destructors-invalid/drop-array.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-ast-probe globals %S/Inputs/destructors-invalid/drop-global.cpp 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: emitrust-ast-probe --emit=c globals %S/Inputs/destructors-invalid/drop-global.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=DROPGLOBAL
// RUN: emitrust-ast-probe --emit=check globals %S/Inputs/destructors-invalid/drop-global.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-static-local.cpp 2>&1 | FileCheck %s --check-prefix=STATICLOCAL
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-byvalue-param.cpp 2>&1 | FileCheck %s --check-prefix=BYVALPARAM
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-byvalue-return.cpp 2>&1 | FileCheck %s --check-prefix=BYVALRET
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-nested-block.cpp 2>&1 | FileCheck %s --check-prefix=NESTEDBLOCK
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-switch-case.cpp 2>&1 | FileCheck %s --check-prefix=SWITCHCASE
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-for-init.cpp 2>&1 | FileCheck %s --check-prefix=FORINIT
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-goto.cpp 2>&1 | FileCheck %s --check-prefix=GOTO
// RUN: not emitrust-import-c %S/Inputs/destructors-invalid/drop-for-inc-call.cpp 2>&1 | FileCheck %s --check-prefix=FORINCCALL
// RUN: emitrust-cc --recover --emit=rust %S/Inputs/destructors-invalid/drop-nested-block.cpp | FileCheck %s --check-prefix=NESTEDBLOCKREC --implicit-check-not="after inner"
// RUN: emitrust-cc --recover --emit=rust %S/Inputs/destructors-invalid/drop-nested-block.cpp 2>&1 >/dev/null | FileCheck %s --check-prefix=NESTEDBLOCKRECDIAG

// W2.17 located-rejection ledger for user-declared destructors. The wave
// admitted exactly ONE shape -- a non-virtual destructor, defined in this
// translation unit, every object of which is a LOCAL whose `DeclStmt`
// sits directly in a function body, a loop body, or an if/else branch
// (see destructors.cpp). W2.26 widened the CLASS side of that subset --
// a destructor-carrying single public base and a sole-virtual-dtor class
// are admitted, transitively (inheritance-drop.cpp) -- while every
// OBJECT-position gate here still stands, now keyed on the transitive
// predicate (inheritance-drop-invalid.cpp pins the derived-class runs). That subset was
// chosen because it is the subset that byte-diffs clean against
// `clang++ -std=c++23`; EVERY other shape below was MEASURED to diverge,
// and each divergence is a SILENT MISCOMPILE (the crate compiles clean
// and prints different bytes), not a loud failure. This file is the
// ledger that keeps them loud.
//
// The measured divergences, one per case:
//
// * bare nested block / switch case / for-init: the importer FLATTENS a
//   bare `CompoundStmt` (no scope/block op exists in the dialect), and
//   hoists a for-init declaration out of the loop, so the object outlives
//   its C++ lifetime and the drop moves LATER in the output.
// * a `goto`/label in the function: a local is hoisted to function top,
//   so the goto-taken path constructs nothing in C++ but drops in Rust.
// * a destructor-carrying struct MEMBER -- C++ destroys members in REVERSE
//   declaration order, Rust drops fields in FORWARD order.
// * an ARRAY of such objects: C++ destroys in reverse index order, Rust
//   in forward index order -- and `[X; N]` repeat is rustc E0277 anyway
//   (`Copy` is gone from the derive, see the has_drop pin).
// * a global/static object: C++ destroys it at exit, a Rust `static`
//   never drops at all, and the emitter localizes such a global into a
//   function-scope binding whose drop then runs at the WRONG time.
// * by value across a call or return: C++ destroys the callee's parameter
//   COPY as well as the caller's object (two runs of the destructor);
//   Rust moves (one run). The subset models no copy constructor, so there
//   is nothing that could make the counts agree.
// * a for-loop whose INCREMENT can have side effects: C++ destroys the
//   body's locals BEFORE evaluating the increment; the importer lowers a
//   general `for` into a `while` with the increment at the BOTTOM OF THE
//   BODY, i.e. before the drop. Measured swap of `inc`/`dtor` lines.
// * a virtual destructor: ADMITTED since W2.26 for the class whose SOLE
//   virtual member is the destructor (destruction of a value is static,
//   and every site where dynamism could be observed is already a located
//   rejection) -- the pin moved FORWARD to
//   test/Import/Cpp/inheritance-drop.cpp. W2.19a widened the admission
//   to virtual METHODS beside the destructor (values only); the dynamic
//   residual (a virtual call through a pointer) is pinned in
//   inheritance-drop-invalid.cpp and virtual-methods-values-invalid.cpp.
// * a destructor with no definition in THIS translation unit: an
//   uncalled, undefined method is silently DROPPED from emission, and
//   nothing ever calls a destructor -- so the class would emit with NO
//   `impl Drop` at all and lose every side effect silently.
//
// The generic `unsupported: user-declared destructor` wording is RETAINED
// (and still tabulated as `cxx-destructor`) for the residual shape a
// union destructor is; test/Import/Cpp/methods-invalid.cpp's `destructor`
// case moved FORWARD to that shape rather than loosening.

// Input file Inputs/destructors-invalid/no-body.cpp.
// NOBODY: no-body.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: destructor with no definition in this translation unit

// Input file Inputs/destructors-invalid/union-dtor.cpp.
// UNIONDTOR: union-dtor.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: user-declared destructor

// Input file Inputs/destructors-invalid/dtor-name-clash.cpp.
// The destructor's module symbol is `<Struct>_dtor`, so a member function
// literally spelled `dtor` would land on the same symbol -- and the
// overload-suffix counter deliberately SKIPS destructors, so it could not
// disambiguate them either. (A member spelled `drop` is fine and is
// exercised positively in test/EndToEnd/cpp-destructor.cpp: it takes
// `<Struct>_drop`, which is precisely why the destructor does not.)
// DTORCLASH: dtor-name-clash.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: destructor collides with the member function 'dtor'

// Input file Inputs/destructors-invalid/drop-member.cpp.
// MEMBER: drop-member.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: struct member of a class with a destructor

// Input file Inputs/destructors-invalid/drop-member-array.cpp.
// An ARRAY-typed member of a destructor-carrying class is the same member
// hazard: the element type is what decides, not the array wrapper.
// MEMBERARRAY: drop-member-array.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: struct member of a class with a destructor

// Input file Inputs/destructors-invalid/drop-array.cpp.
// ARRAY: drop-array.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: array of a class with a destructor

// Input file Inputs/destructors-invalid/drop-global.cpp.
// GLOBAL: drop-global.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global or static object of a class with a destructor

// Input file Inputs/destructors-invalid/drop-static-local.cpp.
// A function-local `static` is module-level state with the same
// never-dropped hazard as a file-scope global.
// STATICLOCAL: drop-static-local.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global or static object of a class with a destructor

// Input file Inputs/destructors-invalid/drop-byvalue-param.cpp.
// BYVALPARAM: drop-byvalue-param.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: class with a destructor passed or returned by value

// Input file Inputs/destructors-invalid/drop-byvalue-return.cpp.
// BYVALRET: drop-byvalue-return.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: class with a destructor passed or returned by value

// Input file Inputs/destructors-invalid/drop-nested-block.cpp.
// NESTEDBLOCK: drop-nested-block.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: object of a class with a destructor outside a function, loop, or branch body
// FR-42 recovery composes. The CLASS is admissible -- only this USE of it
// is not -- so `impl Drop for S` still reaches the output; what is refused
// is the FUNCTION, which becomes an `unimplemented!()` stub carrying the
// rejection wording verbatim. Nothing from its body (the misplaced object,
// the `after inner` print) survives, so no wrong drop point can be emitted.
// NESTEDBLOCKREC: pub fn use_() -> i32 {
// NESTEDBLOCKREC-NEXT: unimplemented!("unsupported: object of a class with a destructor outside a function, loop, or branch body")
// NESTEDBLOCKREC: impl Drop for S {
//
// And it tabulates under the wave's new blocker tag, which is what makes
// the front rankable in the RealWorld/progress-JSON survey.
// NESTEDBLOCKRECDIAG: warning: unsupported: object of a class with a destructor outside a function, loop, or branch body
// NESTEDBLOCKRECDIAG: stubbed 'use_' [cxx-drop-scope]
// NESTEDBLOCKRECDIAG: cxx-drop-scope 1

// Input file Inputs/destructors-invalid/drop-switch-case.cpp.
// SWITCHCASE: drop-switch-case.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: object of a class with a destructor outside a function, loop, or branch body

// Input file Inputs/destructors-invalid/drop-for-init.cpp.
// FORINIT: drop-for-init.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: object of a class with a destructor outside a function, loop, or branch body

// Input file Inputs/destructors-invalid/drop-goto.cpp.
// GOTO: drop-goto.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: object of a class with a destructor outside a function, loop, or branch body

// Input file Inputs/destructors-invalid/drop-for-inc-call.cpp.
// FORINCCALL: drop-for-inc-call.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: object of a class with a destructor in a loop whose increment has side effects
