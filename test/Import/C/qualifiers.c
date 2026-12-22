// RUN: emitrust-import-c %s | FileCheck %s
// RUN: emitrust-ast-probe restrict-params %s > %t.restrict.mlir
// RUN: emitrust-ast-probe --twin restrict-params %s > %t.plain.mlir
// RUN: diff %t.plain.mlir %t.restrict.mlir
// RUN: emitrust-ast-probe --shape restrict-params %s | FileCheck %s --check-prefix=RESTRICT
// RUN: emitrust-ast-probe cast-away-const %s > %t.cast.mlir
// RUN: diff %t.plain.mlir %t.cast.mlir
// RUN: emitrust-ast-probe --shape cast-away-const %s | FileCheck %s --check-prefix=CASTAWAY

// C99-7 type qualifiers, accepted side. const maps positionally: a
// never-written const global (scalar or array) is a `const`-marked
// emitrust.global (an immutable Rust `static`), a `static const` local
// becomes the same mangled module global, a const-qualified local keeps
// the ordinary variable/alloca lowering (writes are already a clang
// frontend error, and mem2reg renders the SSA form as immutable lets),
// and a const pointee (`const int *p`) classifies exactly like its
// unqualified spelling — the parameter shape (mut_ref or slice) comes
// from the region analysis, not the qualifier. restrict is an aliasing
// hint the region analysis is already stricter than: it is accepted and
// ignored, so a restrict-qualified parameter imports identically to the
// unqualified one. Qualification-only pointer casts (adding or dropping
// const) are transparent (CTS-P2 peeling). volatile and _Atomic are
// rejected by policy (see qualifiers-invalid.c) with one exception:
// qualifiers on a parameter OBJECT itself (`volatile int v`,
// `int x[volatile 5]` which adjusts to `int * volatile x`) are
// body-local, never part of the function type, and accepted-and-ignored
// (c-testsuite 00162).

// Const globals: scalar and array both carry the `const` marker.
const int SCALE = 3;
const short STEPS[4] = {1, 2, 3, 4};
// CHECK-DAG: emitrust.global const @SCALE <3 : i32> : i32
// CHECK-DAG: emitrust.global const @STEPS <[1 : i16, 2 : i16, 3 : i16, 4 : i16]> : !emitrust.array<4xi16>

// A const pointee classifies like `int *`: deref-only stays a scalar
// mut_ref reference.
int read_const(const int *p) { return *p; }
// CHECK-LABEL: func.func @read_const
// CHECK-SAME: (%[[P:.*]]: !emitrust.mut_ref<i32>)
// CHECK: emitrust.deref %[[P]] : (!emitrust.mut_ref<i32>) -> !emitrust.lvalue<i32>

// A const value parameter is an ordinary by-value scalar.
int scale_by(const int factor) { return factor * 2; }
// CHECK-LABEL: func.func @scale_by
// CHECK-SAME: (%{{.*}}: i32) -> i32

// restrict on a deref-only parameter: identical to the unqualified
// mut_ref shape. Static analysis reports `restrict` in every spelling, so
// this file spells the two parameters below without it and
// emitrust-ast-probe's `restrict-params` case adds it in the parsed AST
// (`const int *restrict p`, `const int *restrict a`, references and the
// two function types included,
// exactly as Sema types them): the RUN lines above show that import
// prints the very module the unqualified spelling does. The --shape dump
// prints clang's default type spelling, `__restrict`.
// RESTRICT-LABEL: case:
// RESTRICT:       function 'deref_restrict' 'int (const int *__restrict)'
// RESTRICT-NEXT:    param 'p' 'const int *__restrict'
// RESTRICT:             DeclRefExpr 'const int *__restrict' lvalue ParmVar 'p'
// RESTRICT:       function 'sum_restrict' 'int (const int *__restrict, int)'
// RESTRICT-NEXT:    param 'a' 'const int *__restrict'
// RESTRICT-LABEL: parsed:
// RESTRICT:       function 'deref_restrict' 'int (const int *)'
// RESTRICT-NEXT:    param 'p' 'const int *'
int deref_restrict(const int *p) { return *p; }
// CHECK-LABEL: func.func @deref_restrict
// CHECK-SAME: (%[[R:.*]]: !emitrust.mut_ref<i32>)
// CHECK: emitrust.deref %[[R]] : (!emitrust.mut_ref<i32>) -> !emitrust.lvalue<i32>

// const + restrict on a subscripted parameter: the region analysis
// still drives the shape (here the owner-promoted array of main).
int sum_restrict(const int *a, int n) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s = s + a[i];
  return s;
}
// CHECK-LABEL: func.func @sum_restrict
// CHECK: emitrust.subscript

// A qualifier inside a parameter's array bound applies to the adjusted
// pointer object itself (`int * volatile x`), which is body-local:
// accepted and ignored, the parameter classifies exactly like
// `int x[5]` (here: owner-promoted with its lone array argument).
void qual_array(int x[volatile 5]) { x[3] = 42; }
// CHECK-LABEL: func.func @qual_array
// CHECK-SAME: (%{{.*}}: !emitrust.mut_ref<!emitrust.struct<"Owner_main_q">>, %{{.*}}: i64)

// A top-level qualifier on a by-value scalar parameter is likewise a
// body-local copy, stripped by the same step before any mapping:
// accepted and ignored. The array-bound volatile form is qual_array above
// (c-testsuite 00162); `volatile int v` itself is pinned from a built clang
// AST in test/Import/AST/volatile-scalar-param.test, because static
// analysis reports a volatile by-value parameter in every legal spelling.
int top_qual_value(const int v) { return v + 1; }
// CHECK-LABEL: func.func @top_qual_value
// CHECK-SAME: (%{{.*}}: i32) -> i32

// Qualification-only casts peel (CTS-P2): `(const int *)&x` and the
// cast back to `int *` are both transparent, so the write through `mp`
// and the read through `cp` resolve to the same variable place. Static
// analysis reports the cast that drops const in every spelling, so `mp`
// is spelled `&x` here and emitrust-ast-probe's `cast-away-const` case
// makes its initializer `(int *)cp` as Sema builds it (CASTAWAY); the
// RUN lines above show both import to the same module.
// CASTAWAY-LABEL: case:
// CASTAWAY:         DeclStmt 'mp' 'int *'
// CASTAWAY-NEXT:      CStyleCastExpr 'int *' prvalue <NoOp>
// CASTAWAY-NEXT:        ImplicitCastExpr 'const int *' prvalue <LValueToRValue>
// CASTAWAY-NEXT:          DeclRefExpr 'const int *' lvalue Var 'cp'
// CASTAWAY-LABEL: parsed:
// CASTAWAY:         DeclStmt 'mp' 'int *'
// CASTAWAY-NEXT:      UnaryOperator 'int *' prvalue '&'
int cast_qualifiers(void) {
  int x = 9;
  const int *cp = (const int *)&x;
  int *mp = &x;
  *mp = 11;
  return *cp;
}
// CHECK-LABEL: func.func @cast_qualifiers
// CHECK: %[[X:.*]] = emitrust.variable named "x" : !emitrust.lvalue<i32>
// CHECK: %[[C9:.*]] = arith.constant 9 : i32
// CHECK: emitrust.assign %[[X]] = %[[C9]] : !emitrust.lvalue<i32>
// CHECK: %[[C11:.*]] = arith.constant 11 : i32
// CHECK: emitrust.assign %[[X]] = %[[C11]] : !emitrust.lvalue<i32>
// CHECK: emitrust.load %[[X]] : (!emitrust.lvalue<i32>) -> i32

// A `const char *` bound to a string literal keeps the const-marked
// backing array of the literal region (CTS-P1).
int string_arg(void) {
  const char *s = "hi";
  int n = 0;
  while (*s) { n++; s++; }
  return n;
}
// CHECK-LABEL: func.func @string_arg
// CHECK: emitrust.variable const <[104 : i8, 105 : i8, 0 : i8]> : !emitrust.lvalue<!emitrust.array<3xi8>>

int main(void) {
  // A const local scalar keeps the ordinary variable lowering; its
  // address feeds the const-pointee parameter through the usual mut
  // borrow (the emitted binding is mutable, which is sound: clang has
  // already rejected any write through a const lvalue).
  const int local = 5;
  // CHECK-LABEL: func.func @c_main
  // CHECK: %[[L:.*]] = emitrust.variable named "local" : !emitrust.lvalue<i32>
  // CHECK: emitrust.assign %[[L]] = %{{.*}} : !emitrust.lvalue<i32>
  // A const local array takes the same place + per-element-assign
  // lowering as a mutable one.
  const int arr[2] = {10, 20};
  // CHECK: %[[ARR:.*]] = emitrust.variable named "arr" : !emitrust.lvalue<!emitrust.array<2xi32>>
  // CHECK: emitrust.subscript %[[ARR]][%{{.*}}]
  // A function-local `static const` is a mangled const module global.
  static const int cached = 40;
  int r = read_const(&local);
  // CHECK: %[[LREF:.*]] = emitrust.addr_of mut %[[L]] : (!emitrust.lvalue<i32>) -> !emitrust.mut_ref<i32>
  // CHECK: call @read_const(%[[LREF]])
  r = r + arr[0] + arr[1];
  // Reading a const global stages through global_load like any global.
  r = r + scale_by(SCALE);
  // CHECK: emitrust.global_load @SCALE : i32
  // CHECK: call @scale_by(
  int y = 6;
  r = r + deref_restrict(&y);
  // CHECK: call @deref_restrict(
  int buf[3] = {7, 8, 9};
  r = r + sum_restrict(buf, 3);
  // CHECK: call @sum_restrict(
  int q[5] = {0, 0, 0, 0, 0};
  qual_array(q);
  // CHECK: call @qual_array(
  r = r + q[3] + top_qual_value(r);
  // CHECK: call @top_qual_value(
  r = r + cast_qualifiers();
  r = r + string_arg();
  r = r + SCALE + cached;
  // CHECK: emitrust.global_load @c_main_cached : i32
  int t = 0;
  for (int i = 0; i < 4; i++) t = t + STEPS[i];
  // CHECK: emitrust.global_load @STEPS : !emitrust.array<4xi16>
  return r + t;
}
// CHECK: emitrust.global const @c_main_cached <40 : i32> : i32
