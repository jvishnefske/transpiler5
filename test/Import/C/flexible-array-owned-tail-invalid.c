// FR-94 frontier: what the owned-tail admission does NOT claim, pinned so
// nothing silently emits wrong code.
//   - A whole-record assignment of an admitted record is a LOCATED rejection:
//     C's FAM assignment copies the fields and NOT the tail, while any Rust
//     rendering of the owned-Vec representation either moves or clones the
//     tail — no spelling reproduces C, so the shape must not import.
//   - A PADDING-GAP layout (offsetof(tail) != sizeof) is outside the
//     admission: C legally indexes the tail below sizeof there, which the
//     tail-only Vec cannot represent. Its accesses keep the historical FAM
//     wording and its allocations get the dedicated FAM-alloc rejection.
//   - FR-95 FLIPPED the non-u8 arm: a Vec-mappable typed FAM leaf
//     (hs_index's `int16_t index[]`) is now ADMITTED, so the frontier moves
//     to the typed-tail COUNT ARITHMETIC and VIEWS:
//     - a multiply factor that does not fold to sizeof(elem) (`n * 3`), and
//       FR-94's plain-add byte form over a typed tail (`sizeof(S) + n` — no
//       compile-time division), keep the dedicated FAM-alloc rejection;
//     - a typed tail behind a gap layout keeps the same alloc rejection
//       (the gap gate is element-independent);
//     - a mismatched-element or void view of a typed tail rejects at the
//       binding (the void wildcard is byte-granular and stays u8-only), and
//       a byte-view CAST of a typed tail keeps the non-address rejection;
//     - an element with no Vec mapping (long double) stays entirely on the
//       historical rejections (alloc AND access wordings).
//   - A FAM record reached through an extern pointer has no recognized
//     allocation; the access stays located.
//   - The malloc RE-BINDING form (`d = malloc(...)` after the declaration)
//     is not the declaration-bound owned-tail shape; it gets the dedicated
//     FAM-alloc rejection instead of the old over-counted struct-array
//     backing (which mis-sized the allocation as tail-bytes/sizeof extra
//     whole records).
//   - `free` of a FAM-record parameter that is NOT a free-only wrapper
//     keeps the historical unrooted-free wording.
//
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/assign.c 2>&1 | FileCheck %s --check-prefix=ASSIGN
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/gap-alloc.c 2>&1 | FileCheck %s --check-prefix=GAPALLOC
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/gap-access.c 2>&1 | FileCheck %s --check-prefix=GAPACCESS
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/typed-mismatch.c 2>&1 | FileCheck %s --check-prefix=TYPEDMIS
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/typed-addform.c 2>&1 | FileCheck %s --check-prefix=TYPEDADD
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/typed-gap.c 2>&1 | FileCheck %s --check-prefix=TYPEDGAP
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/typed-decay-mismatch.c 2>&1 | FileCheck %s --check-prefix=TYPEDDECAY
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/typed-void-view.c 2>&1 | FileCheck %s --check-prefix=TYPEDVOID
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/typed-byte-view.c 2>&1 | FileCheck %s --check-prefix=TYPEDBYTE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/nonvec-tail-alloc.c 2>&1 | FileCheck %s --check-prefix=NONVECALLOC
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/nonvec-tail-access.c 2>&1 | FileCheck %s --check-prefix=NONVECACCESS
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/extern-ptr.c 2>&1 | FileCheck %s --check-prefix=EXTERNPTR
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/rebind.c 2>&1 | FileCheck %s --check-prefix=REBIND
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/free-non-wrapper.c 2>&1 | FileCheck %s --check-prefix=FREENW
// RUN: not emitrust-import-c %S/Inputs/flexible-array-owned-tail-invalid/global-record.c 2>&1 | FileCheck %s --check-prefix=GLOBAL

// Input file Inputs/flexible-array-owned-tail-invalid/assign.c.
// ASSIGN: assign.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: whole-record assignment of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/gap-alloc.c.
// GAPALLOC: gap-alloc.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: unrecognized allocation of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/gap-access.c.
// GAPACCESS: gap-access.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: flexible array member access

// Input file Inputs/flexible-array-owned-tail-invalid/typed-mismatch.c.
// TYPEDMIS: typed-mismatch.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: unrecognized allocation of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/typed-addform.c.
// TYPEDADD: typed-addform.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: unrecognized allocation of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/typed-gap.c.
// TYPEDGAP: typed-gap.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: unrecognized allocation of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/typed-decay-mismatch.c.
// TYPEDDECAY: typed-decay-mismatch.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-owned-tail-invalid/typed-void-view.c.
// TYPEDVOID: typed-void-view.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer element type does not match its target array

// Input file Inputs/flexible-array-owned-tail-invalid/typed-byte-view.c.
// TYPEDBYTE: typed-byte-view.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-owned-tail-invalid/nonvec-tail-alloc.c.
// NONVECALLOC: nonvec-tail-alloc.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: unrecognized allocation of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/nonvec-tail-access.c.
// NONVECACCESS: nonvec-tail-access.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: flexible array member access

// Input file Inputs/flexible-array-owned-tail-invalid/extern-ptr.c.
// EXTERNPTR: extern-ptr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer variable 'g' has no known target object

// Input file Inputs/flexible-array-owned-tail-invalid/rebind.c.
// REBIND: rebind.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: unrecognized allocation of a flexible-array-member record

// Input file Inputs/flexible-array-owned-tail-invalid/free-non-wrapper.c.
// FREENW: free-non-wrapper.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: free of a pointer not rooted in a recognized allocation

// Input file Inputs/flexible-array-owned-tail-invalid/global-record.c.
// GLOBAL: global-record.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global variable of a flexible-array-member record with an owned tail
