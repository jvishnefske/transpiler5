// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/ptr-to-ptr.c 2>&1 | FileCheck %s --check-prefix=PTRPTR
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/two-dim.c 2>&1 | FileCheck %s --check-prefix=TWOD
// RUN: emitrust-import-c %S/Inputs/pointers-member-array-frontier/union-arm.c 2>&1 | FileCheck %s --check-prefix=UNIONARM
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/volatile-elem.c 2>&1 | FileCheck %s --check-prefix=VOLATILE
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/file-ptr.c 2>&1 | FileCheck %s --check-prefix=FILEPTR
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/local-var.c 2>&1 | FileCheck %s --check-prefix=LOCALVAR
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/global-var.c 2>&1 | FileCheck %s --check-prefix=GLOBALVAR
// RUN: emitrust-import-c %S/Inputs/pointers-member-array-frontier/fnptr-table.c | FileCheck %s --check-prefix=FNPTR
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-frontier/fnptr-table-store.c 2>&1 | FileCheck %s --check-prefix=FNPTRSTORE
// RUN: emitrust-import-c %S/Inputs/pointers-member-array-frontier/fam-tail.c | FileCheck %s --check-prefix=FAMTAIL
// RUN: emitrust-ast-probe local-arrays %S/Inputs/pointers-member-array-frontier/probe.cpp | FileCheck %s --check-prefix=CPP
// RUN: emitrust-ast-probe --emit=check local-arrays %S/Inputs/pointers-member-array-frontier/probe.cpp | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match

// FR-107 frontier: the `[i64; N]` admission covers EXACTLY a
// CONSTANT-length array whose element is a plain DATA pointer to a
// non-pointer. Everything outside that keeps its pre-existing LOCATED
// rejection, and the two shapes that ALREADY worked keep working
// byte-for-byte — a widening that happened by accident would be as much
// a behavior change as a narrowing.
//
//  - an array of POINTER-TO-POINTER (`int **m[4]`): the slot model has no
//    representation for a cursor whose pointee is itself a cursor, and the
//    `getPointeeType()->isPointerType()` guard is the ONLY thing keeping
//    it out. Dropping that guard silently widens the frontier.
//  - a MULTI-DIMENSIONAL pointer array (`int *m[2][3]`): the single
//    `getAsConstantArrayType` peel sees an element of ARRAY type, not a
//    data pointer, so this arm is what pins that the peel stays one deep.
//  - a UNION arm: union arms map through `mapType`, not
//    `mapStructFieldType`, so the admission deliberately does not reach
//    them; a one-slot aliasing model over cursor slots has no meaning.
//    FR-167 PHASE 2 moved this leg's PIN, not this frontier: the arm
//    still gets no `[i64; N]`, but the containing union now falls back to
//    FR-78's opaque blob instead of rejecting, so the leg is a positive
//    check with a `-NOT` guarding that the pointer wording stays gone.
//  - a VOLATILE-qualified element: the volatile scan runs FIRST in
//    `mapStructFieldType`, before any pointer shortcut, and must keep
//    running first.
//  - a FILE* element: an owned stream handle is function-local only, and
//    an array of them must not become inert slots.
//  - a pointer array as a LOCAL or a GLOBAL variable: a separate front
//    entirely (nothing about FR-107 touches non-member positions).
//  - the fn-pointer TABLE (`int (*tab[3])(int)`) already maps to a REAL
//    `!emitrust.fn_ptr` array and already rejects slot stores. A function
//    pointer is not a data pointer, so FR-107 must not touch it.
//  - the FAM tail of pointers (`int *m[]`) is already tolerated as a
//    dropped field under FR-94/95 — an incomplete array is not a
//    `ConstantArrayType`, so FR-107 must not accidentally give it a slot
//    run.
//  - C++ is INCLUDED by deliberate choice: `mapStructFieldType` is shared
//    between the two front ends, the representation is language-neutral,
//    and every element use rejects through the same shared paths. Pinned
//    here so the choice is a decision and not an accident.

// Input file Inputs/pointers-member-array-frontier/ptr-to-ptr.c.
// PTRPTR: ptr-to-ptr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer type outside a parameter position

// Input file Inputs/pointers-member-array-frontier/two-dim.c.
// TWOD: two-dim.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer type outside a parameter position

// Input file Inputs/pointers-member-array-frontier/union-arm.c.
// UNIONARM: emitrust.struct_def @U ["opaque"] [!emitrust.array<16xui8>] {{.*}}emitrust.opaque_union}
// UNIONARM-NOT: pointer type outside a parameter position

// Input file Inputs/pointers-member-array-frontier/volatile-elem.c.
// VOLATILE: volatile-elem.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: volatile-qualified type

// Input file Inputs/pointers-member-array-frontier/file-ptr.c.
// FILEPTR: file-ptr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: FILE* is only supported as a function-local variable

// Input file Inputs/pointers-member-array-frontier/local-var.c.
// LOCALVAR: local-var.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer type outside a parameter position

// Input file Inputs/pointers-member-array-frontier/global-var.c.
// GLOBALVAR: global-var.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer type outside a parameter position

// Input file Inputs/pointers-member-array-frontier/fnptr-table.c.
// FNPTR: emitrust.struct_def @T ["tab"] [!emitrust.array<3x!emitrust.fn_ptr<(i32) -> i32>>]

// Input file Inputs/pointers-member-array-frontier/fnptr-table-store.c.
// FNPTRSTORE: fnptr-table-store.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: assignment to a function-pointer array element

// Input file Inputs/pointers-member-array-frontier/fam-tail.c.
// FAMTAIL: emitrust.struct_def @S ["n"] [i32]

// Input file Inputs/pointers-member-array-frontier/probe.cpp.
// CPP: emitrust.struct_def @H ["n", "m"] [i32, !emitrust.array<4xi64>]
