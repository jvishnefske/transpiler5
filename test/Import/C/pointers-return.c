// RUN: split-file %s %t
// RUN: emitrust-import-c %t/fn-address.c | FileCheck %s
// RUN: emitrust-ast-probe fn-decay-return %t/fn-address.c | FileCheck %s
// RUN: emitrust-ast-probe --shape fn-decay-return %t/fn-address.c | FileCheck %s --check-prefix=DECAY
// RUN: not emitrust-import-c %t/dangling-local.c 2>&1 | FileCheck %s --check-prefix=DANGLING
// RUN: not emitrust-import-c %t/mixed-returns.c 2>&1 | FileCheck %s --check-prefix=MIXED

// CTS-P2: a data-pointer return type classifies by its return sites
// (principal-kind inference: each `return` contributes one located
// constraint). The supported kind is a returned function address behind a
// `void *` (or matching) pointer return type, which returns the plain
// `!emitrust.fn_ptr` value (the 00095 shape). Returning a cursor into a
// callee-local region stays rejected at the offending return — the
// dangling case.

//--- fn-address.c
int target(void);
void *addr(void) { return &target; }
void *decay(void) { return &target; }
int target(void) { return 3; }
// CHECK-LABEL: func.func @addr() -> !emitrust.fn_ptr<() -> i32>
// CHECK: %[[F:.*]] = emitrust.constant <#emitrust.opaque<"Some(target)">> : !emitrust.fn_ptr<() -> i32>
// CHECK: return %[[F]] : !emitrust.fn_ptr<() -> i32>
// CHECK-LABEL: func.func @decay() -> !emitrust.fn_ptr<() -> i32>
// CHECK: emitrust.constant <#emitrust.opaque<"Some(target)">>
// `decay` pins the decayed spelling `return target;`. Static analysis
// reports a bare function designator in every spelling, so it is written
// `&target` above and emitrust-ast-probe's `fn-decay-return` case makes it
// the implicit function-to-pointer decay in the parsed AST; the second RUN
// line holds that module to the same CHECK lines.
// DECAY-LABEL: case:
// DECAY:       function 'decay' 'void *(void)'
// DECAY-NEXT:    CompoundStmt
// DECAY-NEXT:      ReturnStmt
// DECAY-NEXT:        ImplicitCastExpr 'void *' prvalue <BitCast>
// DECAY-NEXT:          ImplicitCastExpr 'int (*)(void)' prvalue <FunctionToPointerDecay>
// DECAY-NEXT:            DeclRefExpr 'int (void)' {{.*}}Function 'target'

//--- dangling-local.c
// Returning a cursor into a callee-local region would dangle: the
// caller's frame never owned the region. The importer's model synthesizes a
// heap allocation's backing in the callee's frame, so returning one is that
// same rejection while the C program stays defined (the caller frees it);
// a stack array's address would really dangle. The compiler builtins keep
// the allocator calls free of a mid-file #include in this split input.
int *first(void) {
  int *a = __builtin_malloc(2 * sizeof(int));
  a[0] = 1;
  return a;
}
int main(void) {
  int *p = first();
  int v = *p;
  __builtin_free(p);
  return v;
}
// DANGLING: dangling-local.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: returned pointer value

//--- mixed-returns.c
// Return sites must agree on one function-pointer signature.
int f1(void) { return 1; }
long f2(long x) { return x; }
void *pick(int c) {
  if (c)
    return &f1;
  return &f2;
}
int main(void) { return 0; }
// MIXED: mixed-returns.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: return sites disagree on the returned function pointer signature
