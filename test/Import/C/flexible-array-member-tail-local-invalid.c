// FR-98 frontier: what the FAM-tail-local-through-Option-member composition
// does NOT claim — and the exact boundary of what composes — pinned so
// nothing silently emits wrong code.
//   - The tail local passed to a SLICE-classified callee (the callee walks
//     its parameter): the member-read root has no `symbols` place to
//     reslice a borrow from, so the argument keeps a located rejection.
//   - Rebinding across two member-read roots joins two disjoint Option
//     payloads into one region: the historical join rejection, naming both
//     objects and both binding sites (the multi-base member model
//     element-checks the FAM member type and can never admit an
//     incomplete-array member, so no dispatch form exists).
//   - A member-read root that is itself REASSIGNED is never recognized
//     (planFamLift's mutatesVar gate), so the tail decay keeps the
//     historical non-address rejection at the binding.
//   - ROOT MOTION (the miscompile gate): a MOVED slice-param root (`hse++`
//     between binding and use) must never import — the member base is
//     re-subscripted at the root's CURRENT cursor per use, so a moved root
//     would silently retarget the local (fr98-f5, the regression pin).
//     The region model records no arithmetic fact for parameters, so the
//     gate is the AST-level mutatesVar re-check at the use.
// MEASURED COMPOSE BOUNDARY (positive arms, the owned-root FR-94/95
// precedent one projection deeper — pinned so the boundary cannot drift):
//   - The tail local passed to an UNDEFINED scalar-ref callee borrows the
//     projected element at the current cursor (`&mut ...index[cur]`).
//   - `&index` + `**pp = 3` decomposes the second-order pointer into the
//     direct projected write.
//   - A NON-CONST tail local rebound MID-LOOP to the SAME member resets
//     its cursor to 0 — a legal rebinding, not a join.
//
// RUN: not emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/escape-slice.c 2>&1 | FileCheck %s --check-prefix=ESCSLICE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/cross-root.c 2>&1 | FileCheck %s --check-prefix=CROSSROOT
// RUN: not emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/rebound-root.c 2>&1 | FileCheck %s --check-prefix=REBIND
// RUN: not emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/root-walk.c 2>&1 | FileCheck %s --check-prefix=ROOTWALK
// RUN: emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/escape-scalar.c | FileCheck %s --check-prefix=ESCSCALAR
// RUN: emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/addrof.c | FileCheck %s --check-prefix=ADDROF
// RUN: emitrust-import-c %S/Inputs/flexible-array-member-tail-local-invalid/rebind-same.c | FileCheck %s --check-prefix=REBINDSAME

// Input file Inputs/flexible-array-member-tail-local-invalid/escape-slice.c.
// ESCSLICE: escape-slice.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer target 'hsi' is not an importable place

// Input file Inputs/flexible-array-member-tail-local-invalid/cross-root.c.
// CROSSROOT: cross-root.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer 'index' would join objects 'a' and 'b' into one region
// CROSSROOT: note: bound to 'a' here
// CROSSROOT: note: bound to 'b' here

// Input file Inputs/flexible-array-member-tail-local-invalid/rebound-root.c.
// REBIND: rebound-root.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-member-tail-local-invalid/root-walk.c.
// ROOTWALK: root-walk.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: member-array binding rooted at a struct-pointer parameter that is itself modified

// Input file Inputs/flexible-array-member-tail-local-invalid/escape-scalar.c.
// ESCSCALAR-LABEL: func.func @f
// ESCSCALAR: %[[OPT:.*]] = emitrust.member %{{.*}}["search_index"] : (!emitrust.lvalue<!emitrust.struct<"enc">>) -> !emitrust.lvalue<!emitrust.opaque<"Option<hs_index>">>
// ESCSCALAR-NEXT: %[[BOR:.*]] = emitrust.method_call %[[OPT]]["as_mut().unwrap"] () : (!emitrust.lvalue<!emitrust.opaque<"Option<hs_index>">>) -> !emitrust.mut_ref<!emitrust.struct<"hs_index">>
// ESCSCALAR-NEXT: %[[HSI:.*]] = emitrust.deref %[[BOR]]
// ESCSCALAR-NEXT: %[[IDX:.*]] = emitrust.member %[[HSI]]["index"]
// ESCSCALAR-NEXT: %[[ELT:.*]] = emitrust.subscript %[[IDX]][%{{.*}}] : (!emitrust.lvalue<!emitrust.opaque<"Vec<i16>">>, i64) -> !emitrust.lvalue<i16>
// ESCSCALAR-NEXT: %[[REF:.*]] = emitrust.addr_of mut %[[ELT]] : (!emitrust.lvalue<i16>) -> !emitrust.mut_ref<i16>
// ESCSCALAR-NEXT: call @take(%[[REF]]) : (!emitrust.mut_ref<i16>) -> ()

// Input file Inputs/flexible-array-member-tail-local-invalid/addrof.c.
// ADDROF-LABEL: func.func @f
// ADDROF: %[[AOPT:.*]] = emitrust.member %{{.*}}["search_index"] : (!emitrust.lvalue<!emitrust.struct<"enc">>) -> !emitrust.lvalue<!emitrust.opaque<"Option<hs_index>">>
// ADDROF: %[[AELT:.*]] = emitrust.subscript %{{.*}}[%{{.*}}] : (!emitrust.lvalue<!emitrust.opaque<"Vec<i16>">>, i64) -> !emitrust.lvalue<i16>
// ADDROF: emitrust.assign %[[AELT]] = %{{.*}} : !emitrust.lvalue<i16>

// Input file Inputs/flexible-array-member-tail-local-invalid/rebind-same.c.
// REBINDSAME-LABEL: func.func @f
// REBINDSAME: emitrust.method_call %{{.*}}["as_mut().unwrap"] ()
// REBINDSAME: emitrust.assign %{{.*}} = %{{.*}} : !emitrust.lvalue<i16>
