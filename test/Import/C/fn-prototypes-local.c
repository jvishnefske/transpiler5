// RUN: split-file %s %t
// RUN: emitrust-ast-probe block-scope-prototype %t/block-scope.c > %t/block-scope.mlir
// RUN: FileCheck %s --check-prefix=HOIST < %t/block-scope.mlir
// RUN: emitrust-ast-probe --twin block-scope-prototype %t/block-scope.c > %t/file-scope.mlir
// RUN: diff %t/file-scope.mlir %t/block-scope.mlir
// RUN: emitrust-ast-probe --shape block-scope-prototype %t/block-scope.c | FileCheck %s --check-prefix=LOCAL
// RUN: not emitrust-import-c %t/static-assert.c 2>&1 | FileCheck %s --check-prefix=REJECT

// CTS-S3: a block-scope function prototype has external linkage
// (C11 6.2.2p5), so it is hoisted to module scope and imported through
// the same path as a file-scope prototype: the declared symbol and the
// call come out identical to the file-scope spelling. Other unsupported
// block-scope declarations keep the located rejection.
//
// Static analysis reports a block-scope function declaration in every
// spelling, so block-scope.c declares f1 at file scope and
// emitrust-ast-probe's `block-scope-prototype` case moves that very
// declaration into main as its first statement, a local extern
// declaration that the call and the later definition still refer to, as
// clang builds it for `int f1(const char *);` inside main (LOCAL). The
// diff is the claim above: the module is identical to the file-scope
// spelling's.
// LOCAL-LABEL: case:
// LOCAL:       function 'main' 'int (void)'
// LOCAL-NEXT:    CompoundStmt
// LOCAL-NEXT:      DeclStmt function 'f1' 'int (const char *)' local-extern
// LOCAL-LABEL: parsed:
// LOCAL:       function 'main' 'int (void)'
// LOCAL-NEXT:    CompoundStmt
// LOCAL-NEXT:      DeclStmt 's' 'char'

//--- block-scope.c
int f2(const char *);
int f1(const char *);

int main(void) {
  char s = 1;
  if (f1(&s) != f2(&s)) {
    return 1;
  }
  return 0;
}

int f1(const char *p) {
  return *p + 1;
}

int f2(const char *p) {
  return *p + 1;
}
// The block-scope prototype's symbol, call, and definition import exactly
// like the file-scope prototype's.
// HOIST: func.func @c_main
// HOIST: call @f1(%{{.*}}) : (!emitrust.mut_ref<i8>) -> i32
// HOIST: call @f2(%{{.*}}) : (!emitrust.mut_ref<i8>) -> i32
// HOIST: func.func @f1(%{{.*}}: !emitrust.mut_ref<i8>) -> i32
// HOIST: func.func @f2(%{{.*}}: !emitrust.mut_ref<i8>) -> i32

//--- static-assert.c
int main(void) {
  _Static_assert(1, "held");
  return 0;
}
// REJECT: static-assert.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported declaration inside a function body
