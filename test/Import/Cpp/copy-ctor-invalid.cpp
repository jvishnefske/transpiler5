// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/nrvo.cpp 2>&1 | FileCheck %s --check-prefix=NRVO
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/move-ctor.cpp 2>&1 | FileCheck %s --check-prefix=MOVE
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/nonconst-copy.cpp 2>&1 | FileCheck %s --check-prefix=NONCONST
// RUN: not emitrust-ast-probe local-arrays %S/Inputs/copy-ctor-invalid/copy-array.cpp 2>&1 | FileCheck %s --check-prefix=ARRAY
// RUN: emitrust-ast-probe --emit=check local-arrays %S/Inputs/copy-ctor-invalid/copy-array.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/self-copy.cpp 2>&1 | FileCheck %s --check-prefix=SELFCOPY
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/droppy-byvalue.cpp 2>&1 | FileCheck %s --check-prefix=DROPPYBYVAL
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/member-copy.cpp 2>&1 | FileCheck %s --check-prefix=MEMBERCOPY
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/user-assign.cpp 2>&1 | FileCheck %s --check-prefix=USERASSIGN
// RUN: not emitrust-import-c %S/Inputs/copy-ctor-invalid/nonscalar-assign.cpp 2>&1 | FileCheck %s --check-prefix=NONSCALAR
// RUN: not emitrust-ast-probe assignment-argument %S/Inputs/copy-ctor-invalid/value-assign.cpp 2>&1 | FileCheck %s --check-prefix=VALUEASSIGN
// RUN: emitrust-ast-probe --emit=check assignment-argument %S/Inputs/copy-ctor-invalid/value-assign.cpp | FileCheck %S/Inputs/declaration-probe.checks --check-prefix=SHAPE

// W2.23 admitted the user-provided `T(const T&)` copy constructor (see
// copy-ctor.cpp); this file pins everything that MUST stay a located
// rejection, because each shape below has a measured or structural
// divergence no lowering in the subset can close:
//
// * The NRVO-candidate return is the ONE implementation-defined row of the
//   spike's elision table: a `return` of a single named local runs 0 copies
//   by default and 1 under -fno-elide-constructors, on BOTH clang++ and
//   g++, so NO emission is byte-diff-clean against every conforming
//   compiler. Clang's own `ReturnStmt::getNRVOCandidate()` is the oracle --
//   it is non-null on exactly this shape and null on the whole admitted
//   table (two-return functions, param returns, prvalue factories).
// * Move constructors: move counts are elision-dependent too, and the
//   subset has no xvalue/last-use model. The class-level wording is kept.
// * A copy ctor taking non-const `T&` is outside the FR-48 shared-borrow
//   image (the receiver already holds the &mut).
// * An ARRAY of a copy-ctor class: `[T; N]` repeat is rustc E0277 once
//   `Copy` leaves the derive -- the same boundary W2.17 drew for droppy
//   arrays, caught at the declaration instead of in rustc.
// * Self-copy `T b = b;` aliases the &mut receiver with the & source.
// * A copy+DTOR class BY VALUE keeps W2.17's signature gate: native
//   destroys the parameter temp at the end of the CALLER's full-expression
//   while the move-into-callee image drops it inside the callee -- measured
//   divergent with two calls in one expression (the spike's twocall probe).
//   Return-by-value of the same class IS admitted (the temp moves out).
// * The implicit copy ctor of an aggregate holding a copy-ctor member is
//   byte-identical in principle but requires SYNTHESIZING a constructor
//   the AST does not contain -- recorded and deferred, natural rejection.
// * A USER `operator=` stays omitted (FR-112) and its use sites reject
//   honestly; only the IMPLICIT copy-assignment lowers memberwise, and only
//   over scalar fields.

// Input file Inputs/copy-ctor-invalid/nrvo.cpp.
  // NRVO: nrvo.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: NRVO-candidate return of a class with a copy constructor

// Input file Inputs/copy-ctor-invalid/move-ctor.cpp.
// A class declaring a move constructor stays class-level fatal, wholesale --
// even alongside an otherwise admissible copy ctor.
// MOVE: move-ctor.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copy/move/delegating constructor

// Input file Inputs/copy-ctor-invalid/nonconst-copy.cpp.
// NONCONST: nonconst-copy.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copy constructor taking a non-const reference

// Input file Inputs/copy-ctor-invalid/copy-array.cpp.
  // ARRAY: copy-array.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: array of a class with a copy constructor

// Input file Inputs/copy-ctor-invalid/self-copy.cpp.
  // SELFCOPY: self-copy.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: aliasing mutable reference argument and method receiver

// Input file Inputs/copy-ctor-invalid/droppy-byvalue.cpp.
// DROPPYBYVAL: droppy-byvalue.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: class with a destructor passed or returned by value

// Input file Inputs/copy-ctor-invalid/member-copy.cpp.
  // MEMBERCOPY: member-copy.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copy/move construction

// Input file Inputs/copy-ctor-invalid/user-assign.cpp.
  // USERASSIGN: user-assign.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to overloaded operator 'operator=' omitted from class 'U'

// Input file Inputs/copy-ctor-invalid/nonscalar-assign.cpp.
  // NONSCALAR: nonscalar-assign.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: implicit copy assignment of a class with non-scalar members

// Input file Inputs/copy-ctor-invalid/value-assign.cpp. Static analysis
// reports an assignment used as a value in every spelling, so the input is a
// twin with the assignment as its own statement; emitrust-ast-probe's
// `assignment-argument` case moves it back into `take(b = a)` and the
// SHAPE run checks the result against clang's parse of that spelling.
  // VALUEASSIGN: value-assign.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: implicit copy assignment in value position
