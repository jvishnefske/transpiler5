// RUN: split-file %s %t
// RUN: not emitrust-ast-probe variadic %t/va-copy.c 2>&1 | FileCheck %s --check-prefix=VACOPY
// RUN: emitrust-ast-probe --emit=check variadic %t/va-copy.c | FileCheck %s --check-prefix=REPARSE
// RUN: not emitrust-ast-probe variadic %t/ap-escape.c 2>&1 | FileCheck %s --check-prefix=ESCAPE
// RUN: emitrust-ast-probe --emit=check variadic %t/ap-escape.c | FileCheck %s --check-prefix=REPARSE
// RUN: not emitrust-ast-probe variadic %t/addr-of.c 2>&1 | FileCheck %s --check-prefix=ADDROF
// RUN: emitrust-ast-probe --emit=check variadic %t/addr-of.c | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
//
// The variadic definitions are the subject, and static analysis reports every
// variadic DEFINITION (c:S923) though not a variadic prototype, so each part
// below is the program's Sonar-clean TWIN: each definition is spelled as its
// variadic prototype followed by `va_def_<name>` taking the fixed parameters
// (with va_start spelled as a call of the `va_start_of` stand-in), and
// emitrust-ast-probe's `variadic` case (tools/emitrust-ast-probe/
// DeclarationCases.cpp) turns that back into the original variadic definition
// in the parsed AST -- name, type, references and the __builtin_va_start call
// as Sema builds them -- before the importer runs. REPARSE shows the changed
// unit is the tree clang builds from the original's C.

// Boundaries of va_list monomorphization (varargs-monomorph.c). The
// bounded shape is: ap never escapes the variadic definition, no
// va_copy, and every call to the variadic is a direct call (so the
// clone set is enumerable). Each violation is a located rejection with
// its own wording; defs whose bodies use va_list in other out-of-scope
// ways keep the blanket "variadic function definition" rejection
// (varargs-def-invalid.c).

// va_copy duplicates the consumption cursor into a second va_list
// object; the cloned-cursor lifetime rules are out of scope.
//--- va-copy.c
void va_start_of(__builtin_va_list ap, ...);
int vc(int n, ...);
int va_def_vc(int n) {
  __builtin_va_list ap;
  __builtin_va_list aq;
  va_start_of(ap, n);
  __builtin_va_copy(aq, ap);
  int v = __builtin_va_arg(aq, int);
  __builtin_va_end(aq);
  __builtin_va_end(ap);
  return n + v;
}
int main(void) {
  vc(1, 2);
  return 0;
}
// VACOPY: va-copy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: va_copy

// ap passed to another function escapes the definition: the callee
// would consume varargs the monomorphizer cannot see.
//--- ap-escape.c
int vhelp(__builtin_va_list ap);
void va_start_of(__builtin_va_list ap, ...);
void vd(int n, ...);
void va_def_vd(int n) {
  __builtin_va_list ap;
  va_start_of(ap, n);
  vhelp(ap);
  __builtin_va_end(ap);
}
int main(void) {
  vd(1, 2);
  return 0;
}
// ESCAPE: ap-escape.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: va_list escapes variadic definition

// Taking the address of a va_list-using variadic definition makes its
// call sites non-enumerable (indirect calls could reach it), so the
// address-of is rejected even when direct calls also exist.
//--- addr-of.c
void va_start_of(__builtin_va_list ap, ...);
int va(int n, ...);
int va_def_va(int n) {
  __builtin_va_list ap;
  va_start_of(ap, n);
  int v = __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return n + v;
}
int main(void) {
  void *h = (void *)&va;
  va(1, 2);
  return h == 0;
}
// ADDROF: addr-of.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: address of variadic definition
