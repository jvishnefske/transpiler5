// FR-96 frontier: what the member-held owned-FAM-record lift does NOT claim,
// pinned so nothing silently emits wrong code.
//   - Address-of the member (`&e->search_index`) escapes the Option-member
//     model: the second-order binding keeps its historical rejection (and
//     the field poisons, so it never lifts).
//   - Pointer arithmetic on the member (`e->search_index++`) needs runtime
//     cursor state the owned member does not have.
//   - The member-read local may not ESCAPE the per-use projection: stored to
//     a global it keeps the non-address rejection; returned it keeps the
//     returned-pointer rejection (the FR-94 owned-return arm only claims
//     famAllocLocals, never member-read locals).
//   - A whole-record assignment of the CONTAINER keeps FR-94's rejection —
//     that arm is exactly what makes the Option field sound (no fields-only
//     copy can duplicate or drop the owned payload).
//   - An UNRECOGNIZED alloc form into the member (no sizeof(S) addend)
//     poisons the field: every use keeps the member-wall wording — never a
//     silently mis-sized Some.
//   - A SELF-REFERENTIAL pointer field (pointee record == container) is
//     excluded (an `Option<S>` field inside S would be an infinite-size
//     type): it stays on the member wall.
//   - SCOPE (this wave): only containers that are THEMSELVES admitted FAM
//     records (already non-Copy) lift the member. A NON-FAM container keeps
//     its historical i64 slot AND its whole-record Copy semantics — pinned
//     POSITIVE below so the scope boundary cannot drift silently.
//
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/addrof.c 2>&1 | FileCheck %s --check-prefix=ADDROF
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/arith.c 2>&1 | FileCheck %s --check-prefix=ARITH
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/escape-global.c 2>&1 | FileCheck %s --check-prefix=ESCGLOB
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/escape-return.c 2>&1 | FileCheck %s --check-prefix=ESCRET
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/container-copy.c 2>&1 | FileCheck %s --check-prefix=CONTCOPY
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/bad-alloc.c 2>&1 | FileCheck %s --check-prefix=BADALLOC
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/self-ref.c 2>&1 | FileCheck %s --check-prefix=SELFREF
// RUN: emitrust-import-c %S/Inputs/flexible-array-owned-member-invalid/non-fam-container.c | FileCheck %s --check-prefix=NONFAM

// Input file Inputs/flexible-array-owned-member-invalid/addrof.c.
// ADDROF: addrof.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-to-pointer variable assigned a value that is not the address of a local pointer variable

// Input file Inputs/flexible-array-owned-member-invalid/arith.c.
// ARITH: arith.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: ++/-- on this pointer expression

// Input file Inputs/flexible-array-owned-member-invalid/escape-global.c.
// ESCGLOB: escape-global.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-owned-member-invalid/escape-return.c.
// ESCRET: escape-return.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: returned pointer value (only a returned function address has a representation; a cursor into a callee-local region would dangle)

// Input file Inputs/flexible-array-owned-member-invalid/container-copy.c.
// CONTCOPY: container-copy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: whole-record assignment of a flexible-array-member record

// Input file Inputs/flexible-array-owned-member-invalid/bad-alloc.c.
// BADALLOC: bad-alloc.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer struct member 'search_index' is used outside the static-binding model
// BADALLOC: note: first unresolvable use is here

// Input file Inputs/flexible-array-owned-member-invalid/self-ref.c.
// SELFREF: self-ref.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer struct member 'next' is used outside the static-binding model

// Input file Inputs/flexible-array-owned-member-invalid/non-fam-container.c.
// NONFAM: emitrust.struct_def @enc2 ["n", "search_index"] [ui16, i64]
// NONFAM-LABEL: func.func @clone2
// NONFAM: %[[V:.*]] = emitrust.load %{{.*}} : (!emitrust.lvalue<!emitrust.struct<"enc2">>) -> !emitrust.struct<"enc2">
// NONFAM-NEXT: emitrust.assign %{{.*}} = %[[V]] : !emitrust.lvalue<!emitrust.struct<"enc2">>
