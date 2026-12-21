// RUN: emitrust-import-c %s > %t.annotated.mlir
// RUN: sed '/\[\[fallthrough\]\];/d' %s > %t.twin.cpp
// RUN: emitrust-import-c %t.twin.cpp > %t.twin.mlir
// RUN: diff %t.twin.mlir %t.annotated.mlir
// RUN: FileCheck %s < %t.annotated.mlir

// FR-287, the C++ spelling: `[[fallthrough]];` is accepted by the importer's
// C++ path and lowered exactly like the null statement it annotates. clang
// builds the same `AttributedStmt` (a `FallThroughAttr` over a `NullStmt`)
// for it as for C's `__attribute__((fallthrough));`, so the invariant is the
// same: the output is BYTE-IDENTICAL to the twin with every annotation line
// deleted, and the CHECK lines pin that the functions were translated at all
// (an identity of two rejections would prove nothing).

// CHECK-LABEL: func.func @ladder
// CHECK: cf.switch
// CHECK-LABEL: func.func @mid_break
// CHECK: cf.switch
int ladder(int x) {
  int acc = 0;
  switch (x) {
  case 0:
    acc += 1;
    [[fallthrough]];
  case 1:
    acc += 2;
    [[fallthrough]];
  default:
    break;
  }
  return acc;
}

int mid_break(int x) {
  int acc = 0;
  switch (x) {
  case 0:
    acc += 1;
    break;
  case 1:
    acc += 2;
    [[fallthrough]];
  default:
    acc += 8;
  }
  return acc;
}
