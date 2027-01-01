// RUN: split-file %s %t
// RUN: not emitrust-ast-probe volatile-local %t/volatile-local.c 2>&1 | FileCheck %s --check-prefix=VOLLOCAL
// RUN: emitrust-ast-probe --twin volatile-local %t/volatile-local.c | FileCheck %s --check-prefix=VOLLOCAL-TWIN
// RUN: emitrust-ast-probe --shape volatile-local %t/volatile-local.c | FileCheck %s --check-prefix=VOLLOCAL-SHAPE
// RUN: not emitrust-import-c %t/volatile-global.c 2>&1 | FileCheck %s --check-prefix=VOLGLOBAL
// RUN: not emitrust-import-c %t/volatile-param-pointee.c 2>&1 | FileCheck %s --check-prefix=VOLPARAM
// RUN: not emitrust-import-c %t/volatile-field.c 2>&1 | FileCheck %s --check-prefix=VOLFIELD
// RUN: not emitrust-ast-probe volatile-pointer-itself %t/volatile-pointer-itself.c 2>&1 | FileCheck %s --check-prefix=VOLPTR
// RUN: emitrust-ast-probe --twin volatile-pointer-itself %t/volatile-pointer-itself.c | FileCheck %s --check-prefix=VOLPTR-TWIN
// RUN: emitrust-ast-probe --shape volatile-pointer-itself %t/volatile-pointer-itself.c | FileCheck %s --check-prefix=VOLPTR-SHAPE
// RUN: not emitrust-import-c %t/volatile-return.c 2>&1 | FileCheck %s --check-prefix=VOLRET
// RUN: not emitrust-import-c %t/volatile-cast.c 2>&1 | FileCheck %s --check-prefix=VOLCAST
// RUN: not emitrust-import-c %t/atomic-local.c 2>&1 | FileCheck %s --check-prefix=ATOMICLOCAL
// RUN: not emitrust-import-c %t/atomic-global.c 2>&1 | FileCheck %s --check-prefix=ATOMICGLOBAL

// C99-7 type qualifiers, rejected side. volatile has no counterpart in
// the emitted single-threaded Rust model (no MMIO, no signal handlers,
// no setjmp), so every position where a volatile-qualified type reaches
// the importer — locals, globals, parameters (pointee or the pointer
// itself), struct fields, return types — is a located rejection rather
// than a silent qualifier drop. A cast that introduces volatile refuses
// the CTS-P2 qualification peel, so the site keeps a located rejection
// too. _Atomic is likewise rejected with a precise message.
//
// Static analysis reports a volatile local (`volatile int x`,
// `int *volatile p`) in every spelling, so volatile-local.c and
// volatile-pointer-itself.c spell those locals plain and
// emitrust-ast-probe's `volatile-local` / `volatile-pointer-itself` cases
// add the qualifier to the parsed declaration and every reference to it,
// as Sema types them (the -SHAPE checks pin that one difference). The
// rejection is the same located diagnostic at the declaration's name; the
// column moved only because the spelling lost its qualifier. --twin imports
// the plain spelling, which is accepted.

//--- volatile-local.c
int main(void) {
  int x = 1;
  return x;
}
// VOLLOCAL: volatile-local.c:2:7: error: unsupported: volatile-qualified type
// VOLLOCAL-TWIN: func.func @c_main() -> i32
// VOLLOCAL-SHAPE-LABEL: case:
// VOLLOCAL-SHAPE:         DeclStmt 'x' 'volatile int'
// VOLLOCAL-SHAPE:         DeclRefExpr 'volatile int' lvalue Var 'x'
// VOLLOCAL-SHAPE-LABEL: parsed:
// VOLLOCAL-SHAPE:         DeclStmt 'x' 'int'

//--- volatile-global.c
volatile int g;
int main(void) { return g; }
// VOLGLOBAL: volatile-global.c:1:14: error: unsupported: volatile-qualified type

//--- volatile-param-pointee.c
int f(const volatile int *p) { return *p; }
int main(void) {
  int x = 2;
  return f(&x);
}
// VOLPARAM: volatile-param-pointee.c:1:27: error: unsupported: volatile-qualified type

//--- volatile-field.c
struct S {
  volatile int v;
};
int main(void) {
  struct S s;
  s.v = 1;
  return s.v;
}
// VOLFIELD: volatile-field.c:2:16: error: unsupported: volatile-qualified type

//--- volatile-pointer-itself.c
int main(void) {
  int x = 3;
  int *p = &x;
  return *p;
}
// VOLPTR: volatile-pointer-itself.c:3:8: error: unsupported: volatile-qualified type
// VOLPTR-TWIN: func.func @c_main() -> i32
// VOLPTR-SHAPE-LABEL: case:
// VOLPTR-SHAPE:         DeclStmt 'p' 'int *volatile'
// VOLPTR-SHAPE:         DeclRefExpr 'int *volatile' lvalue Var 'p'
// VOLPTR-SHAPE-LABEL: parsed:
// VOLPTR-SHAPE:         DeclStmt 'p' 'int *'

//--- volatile-return.c
// The returned pointer maps to a cursor without mapping its pointee, so
// the return type gets its own volatile scan.
volatile int *f(int *p) { return p; }
int main(void) {
  int x = 4;
  return *f(&x) - 4;
}
// VOLRET: volatile-return.c:3:15: error: unsupported: volatile-qualified type

//--- volatile-cast.c
int main(void) {
  int x = 1;
  *(volatile int *)&x = 5;
  return x;
}
// VOLCAST: volatile-cast.c:3:4: error: unsupported pointer expression

//--- atomic-local.c
int main(void) {
  _Atomic int x = 1;
  return x;
}
// ATOMICLOCAL: atomic-local.c:2:15: error: unsupported: _Atomic-qualified type

//--- atomic-global.c
_Atomic int g;
int main(void) { return g; }
// ATOMICGLOBAL: atomic-global.c:1:13: error: unsupported: _Atomic-qualified type
