// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/op-call.cpp 2>&1 | FileCheck %s --check-prefix=OPCALL
// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/member-assign.cpp 2>&1 | FileCheck %s --check-prefix=MEMASSIGN
// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/implicit-assign.cpp 2>&1 | FileCheck %s --check-prefix=IMPLASSIGN
// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/explicit-spelling.cpp 2>&1 | FileCheck %s --check-prefix=EXPLICIT
// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/body-fail-use.cpp 2>&1 | FileCheck %s --check-prefix=BODYUSE
// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/static-fail-use.cpp 2>&1 | FileCheck %s --check-prefix=STATICUSE
// RUN: not emitrust-import-c %S/Inputs/cpp-contained-member-invalid/copy-ctor.cpp 2>&1 | FileCheck %s --check-prefix=COPYCTOR

// FR-112 located-rejection ledger for USES of an OMITTED MEMBER. Containment
// (cpp-contained-member.cpp) keeps a class importable when a member-level
// shape -- an overloaded operator, or a method whose signature or body fails
// to import -- would previously have rejected the whole class. That is only
// sound under the criterion design.md's FR-112 entry derives: an omitted
// member is safe iff every use of it appears in the AST as an EXPLICIT node
// the importer's expression walk visits, so nothing omitted can ever be
// invoked silently. This file is that guarantee, one section per use
// channel.
//
// `op-call` and `member-assign` are the spelled operator uses; the wording
// names the omitted member AND its class so the rejection is rankable
// (ledger tag `cxx-omitted-member`, mirrored in
// lib/ImportC/RejectionLedger.cpp and test/RealWorld/run_realworld.py)
// instead of the pre-FR-112 bare "unsupported callee" that tabulated as
// `other`.
//
// `implicit-assign` is the nastiest channel, and it was already closed
// before this wave: a user `operator=` reached through an ENCLOSING class's
// IMPLICIT copy-assignment (`b = a` on a class whose MEMBER declares the
// operator) still surfaces as a `CXXOperatorCallExpr` naming the enclosing
// class's implicit `operator=` -- an explicit AST node at the assignment.
// W2.23 gave the implicit copy-assignment its own honest lowering path
// (memberwise, scalar fields only): this channel now rejects there, with a
// wording that says what it IS -- the implicit operator= was never
// "omitted", the pre-W2.23 wording the spike flagged as misleading -- and
// the member's own user `operator=` is exactly the non-scalar recursion
// the memberwise image refuses.
//
// `body-fail-use` / `static-fail-use` are the containment channels proper: a
// method whose body fails to import is omitted with its own per-construct
// diagnostic (a warning, since the class still imports), and the call site
// takes `call to unimported method '<mangled>'`. The static variant matters
// separately because a resolved static call renders as an opaque callee
// string the verifier never checks (design.md FR-112 constraint C8), so the
// IMPORT-level rejection pinned here is the only tier that catches it before
// rustc.
//
// `copy-ctor` pins the boundary of containment itself: a copy/move/
// delegating constructor is invoked IMPLICITLY at by-value pass, return and
// init -- there is NO CALL NODE to reject -- so omitting one would
// substitute Rust's bitwise Copy for the user's constructor. On exactly this
// input the native binary prints `1 99`; a contained import would print
// `1 1`. It must NEVER be an omission -- which since W2.23 means either a
// REAL import (the admitted user-provided `T(const T&)` shape now emits a
// genuine method call at every copy point; test/Import/Cpp/copy-ctor.cpp
// pins it) or the class-level gate (every other constructor shape,
// exercised here through the non-const `P(P&)` copy ctor).

// Input file Inputs/cpp-contained-member-invalid/op-call.cpp.
// W2.25 moved this pin forward: by-value `operator+` now IMPORTS
// (test/Import/Cpp/operator-overload.cpp), so the omitted-member channel
// is pinned through `operator+=`, a kind outside the admitted table.
// OPCALL: op-call.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to overloaded operator 'operator+=' omitted from class 'Vec2'

// Input file Inputs/cpp-contained-member-invalid/member-assign.cpp.
// MEMASSIGN: member-assign.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to overloaded operator 'operator=' omitted from class 'Inner'

// Input file Inputs/cpp-contained-member-invalid/implicit-assign.cpp.
// IMPLASSIGN: implicit-assign.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: implicit copy assignment of a class with non-scalar members

// Input file Inputs/cpp-contained-member-invalid/explicit-spelling.cpp.
// The explicit member-call spelling of an OMITTED operator keeps FR-117's
// wording (raised in the member-call dispatch, ahead of the mangled lookup
// that would otherwise leak the empty-base-name symbol `'Vec2_'`). W2.25:
// an admitted, actually-imported operator's explicit spelling now resolves
// (operator-overload.cpp pins `s1.operator==(s2)` positive), so the fence
// is pinned through the non-admitted `operator+=`.
// EXPLICIT: explicit-spelling.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: overloaded operator

// Input file Inputs/cpp-contained-member-invalid/body-fail-use.cpp.
// The omission itself is a WARNING carrying the method's own per-construct
// diagnostic (the class imports); the USE is the error.
// BODYUSE: body-fail-use.cpp:{{[0-9]+}}:{{[0-9]+}}: warning: unsupported pointer expression: CStyleCastExpr (omitted: method 'bad' of class 'C')
// BODYUSE: body-fail-use.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to unimported method 'C_bad'

// Input file Inputs/cpp-contained-member-invalid/static-fail-use.cpp.
// STATICUSE: static-fail-use.cpp:{{[0-9]+}}:{{[0-9]+}}: warning: unsupported pointer expression: CStyleCastExpr (omitted: method 'helper' of class 'Calc')
// STATICUSE: static-fail-use.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to unimported method 'Calc_helper'

// Input file Inputs/cpp-contained-member-invalid/copy-ctor.cpp.
// COPYCTOR: copy-ctor.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copy constructor taking a non-const reference
