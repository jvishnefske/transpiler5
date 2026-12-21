// FR-99 frontier: what the Option-typed owned FAM return does NOT claim,
// pinned so nothing silently emits wrong code. FR-99 admits EXACTLY TWO
// call-site shapes for a nullable allocator — the guarded bind (the null test
// immediately following a declaration-with-initializer, folded to the Option
// discriminant) and the unguarded bind (unwrapped at the binding). Every
// other shape must keep a LOCATED diagnostic; in particular a null test that
// the guard recognition did not claim must NEVER fall through to the
// statically-non-null constant fold, which would silently delete the branch.
//   - Return-position frontier: a returned cursor into the callee's own owned
//     record, a returned parameter, and a mixed owned/borrowed return all keep
//     the verbatim historical returned-pointer wording (cJSON's
//     `cJSON_GetObjectItem` family lives here and stays out).
//   - Null-test frontier: a test that is not the adjacent guard, a guard with
//     an `else`, the `!= NULL` polarity, and a guard body that itself names
//     the bound local (which would read the payload the guard proved absent)
//     each reject at the test.
//   - Call-site frontier: a call used as an argument, dereferenced directly,
//     assigned to a pre-declared local, to a global, through a conditional
//     expression, in a `while` condition, or stored into an FR-96 Option
//     MEMBER — each keeps its own historical wording. The member arm is the
//     dangerous one: FR-96 admits only a DIRECT malloc into the member, and
//     FR-99 must not accidentally open it.
//   - An all-NULL "allocator" is still not an allocator (no owned return
//     site), and a call through a function POINTER cannot be classified at
//     all.
//
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/ret-cursor.c 2>&1 | FileCheck %s --check-prefix=RETCURSOR
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/ret-param.c 2>&1 | FileCheck %s --check-prefix=RETPARAM
// RUN: not emitrust-ast-probe call-mixed-result %S/Inputs/flexible-array-nullable-return-invalid/ret-mixed.c 2>&1 | FileCheck %s --check-prefix=RETMIXED
// RUN: emitrust-ast-probe --shape call-mixed-result %S/Inputs/flexible-array-nullable-return-invalid/ret-mixed.c | FileCheck %s --check-prefix=RETMIXED-SHAPE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/test-late.c 2>&1 | FileCheck %s --check-prefix=TESTLATE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/test-else.c 2>&1 | FileCheck %s --check-prefix=TESTELSE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/test-ne.c 2>&1 | FileCheck %s --check-prefix=TESTNE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/test-guard-uses.c 2>&1 | FileCheck %s --check-prefix=TESTUSES
// RUN: not emitrust-ast-probe call-owned-result %S/Inputs/flexible-array-nullable-return-invalid/call-arg.c 2>&1 | FileCheck %s --check-prefix=CALLARG
// RUN: emitrust-ast-probe --shape call-owned-result %S/Inputs/flexible-array-nullable-return-invalid/call-arg.c | FileCheck %s --check-prefix=CALLARG-SHAPE
// RUN: not emitrust-ast-probe call-owned-result %S/Inputs/flexible-array-nullable-return-invalid/call-deref.c 2>&1 | FileCheck %s --check-prefix=CALLDEREF
// RUN: emitrust-ast-probe --shape call-owned-result %S/Inputs/flexible-array-nullable-return-invalid/call-deref.c | FileCheck %s --check-prefix=CALLDEREF-SHAPE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/call-rebind.c 2>&1 | FileCheck %s --check-prefix=CALLREBIND
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/call-global.c 2>&1 | FileCheck %s --check-prefix=CALLGLOBAL
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/call-cond.c 2>&1 | FileCheck %s --check-prefix=CALLCOND
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/call-while.c 2>&1 | FileCheck %s --check-prefix=CALLWHILE
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/call-member.c 2>&1 | FileCheck %s --check-prefix=CALLMEMBER
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/all-null.c 2>&1 | FileCheck %s --check-prefix=ALLNULL
// RUN: not emitrust-import-c %S/Inputs/flexible-array-nullable-return-invalid/call-fnptr.c 2>&1 | FileCheck %s --check-prefix=CALLFNPTR

// Input file Inputs/flexible-array-nullable-return-invalid/ret-cursor.c.
// RETCURSOR: error: unsupported: returned pointer value (only a returned function address has a representation; a cursor into a callee-local region would dangle)

// Input file Inputs/flexible-array-nullable-return-invalid/ret-param.c.
// RETPARAM: error: unsupported: returned pointer value (only a returned function address has a representation; a cursor into a callee-local region would dangle)

// Input file Inputs/flexible-array-nullable-return-invalid/ret-mixed.c.
// Static analysis reports the never-freed result in every spelling, so the
// file calls a declared-only lookup and the `call-mixed-result` case makes
// the call mixed's (dropping the stand-in declaration), exactly the AST of
// the spelling this part pins (RETMIXED-SHAPE).
// RETMIXED-SHAPE-LABEL: case:
// RETMIXED-SHAPE: DeclRefExpr 'bag *(unsigned short, bag *)' prvalue Function 'mixed'
// RETMIXED-SHAPE-LABEL: parsed:
// RETMIXED-SHAPE: DeclRefExpr 'bag *(unsigned short, bag *)' prvalue Function 'lookup'
// RETMIXED: error: unsupported: returned pointer value (only a returned function address has a representation; a cursor into a callee-local region would dangle)

// Input file Inputs/flexible-array-nullable-return-invalid/test-late.c.
// TESTLATE: error: unsupported: null test of 'b' outside its binding guard (a nullable flexible-array-record allocator result is unwrapped at the guard immediately following the binding)

// Input file Inputs/flexible-array-nullable-return-invalid/test-else.c.
// TESTELSE: error: unsupported: null test of 'b' outside its binding guard (a nullable flexible-array-record allocator result is unwrapped at the guard immediately following the binding)

// Input file Inputs/flexible-array-nullable-return-invalid/test-ne.c.
// TESTNE: error: unsupported: null test of 'b' outside its binding guard (a nullable flexible-array-record allocator result is unwrapped at the guard immediately following the binding)

// Input file Inputs/flexible-array-nullable-return-invalid/test-guard-uses.c.
// TESTUSES: error: unsupported: null test of 'b' outside its binding guard (a nullable flexible-array-record allocator result is unwrapped at the guard immediately following the binding)

// Input file Inputs/flexible-array-nullable-return-invalid/call-arg.c.
// Static analysis reports the never-freed result in every spelling, so the
// file calls a declared-only bag_lookup and the `call-owned-result` case
// makes the call bag_alloc's (dropping the stand-in declaration), exactly
// the AST of the spelling this part pins (CALLARG-SHAPE).
// CALLARG-SHAPE-LABEL: case:
// CALLARG-SHAPE: DeclRefExpr 'bag *(unsigned short)' prvalue Function 'bag_alloc'
// CALLARG-SHAPE-LABEL: parsed:
// CALLARG-SHAPE: DeclRefExpr 'bag *(unsigned short)' prvalue Function 'bag_lookup'
// CALLARG: error: unsupported pointer expression: CallExpr

// Input file Inputs/flexible-array-nullable-return-invalid/call-deref.c.
// Static analysis reports the never-freed result in every spelling, so the
// file calls a declared-only bag_lookup and the `call-owned-result` case
// makes the call bag_alloc's (dropping the stand-in declaration), exactly
// the AST of the spelling this part pins (CALLDEREF-SHAPE).
// CALLDEREF-SHAPE-LABEL: case:
// CALLDEREF-SHAPE: DeclRefExpr 'bag *(unsigned short)' prvalue Function 'bag_alloc'
// CALLDEREF-SHAPE-LABEL: parsed:
// CALLDEREF-SHAPE: DeclRefExpr 'bag *(unsigned short)' prvalue Function 'bag_lookup'
// CALLDEREF: error: unsupported pointer expression: CallExpr

// Input file Inputs/flexible-array-nullable-return-invalid/call-rebind.c.
// CALLREBIND: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-nullable-return-invalid/call-global.c.
// CALLGLOBAL: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-nullable-return-invalid/call-cond.c.
// CALLCOND: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-nullable-return-invalid/call-while.c.
// CALLWHILE: error: unsupported: pointer assigned a non-address value

// Input file Inputs/flexible-array-nullable-return-invalid/call-member.c.
// CALLMEMBER: error: unsupported: pointer struct member 'si' is used outside the static-binding model

// Input file Inputs/flexible-array-nullable-return-invalid/all-null.c.
// ALLNULL: error: unsupported: dereference of an integer-carrier pointer

// Input file Inputs/flexible-array-nullable-return-invalid/call-fnptr.c.
// CALLFNPTR: error: unsupported: function pointer result type
