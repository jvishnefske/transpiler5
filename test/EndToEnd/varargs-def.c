// REQUIRES: cargo
// CTS-P9 (00140): differential regression test for va_list-free variadic
// definitions imported as their fixed prototype. Covers the 00140 shape (a
// by-value struct, a struct pointer, and an int as named parameters, then
// trailing extras dropped at the call site: an int literal, a member of the
// struct by value, and &s), statement-position and value-position calls, a nested
// call feeding a named argument, and the function result feeding both
// printf output and the process exit code. All dropped extras are
// side-effect-free. No struct object is passed through `...` itself (the
// 00140 original passes `s` there); that verbatim shape stays covered by the
// CTestSuite ledger's c-testsuite 00140 differential. Byte-identical stdout and exit codes against the
// clang-built native binary are required.
//
// The variadic definitions are the subject, and static analysis reports every
// variadic DEFINITION (c:S923) though not a variadic prototype, so this file
// is the program's Sonar-clean TWIN: each definition is spelled as its
// variadic prototype followed by `va_def_<name>` taking the fixed parameters
// (with va_start spelled as a call of the `va_start_of` stand-in), and
// emitrust-ast-probe's `variadic` case (tools/emitrust-ast-probe/
// DeclarationCases.cpp) turns that back into the original variadic definition
// in the parsed AST -- name, type, references and the __builtin_va_start call
// as Sema builds them -- then runs emitrust-cc's own import, lowering, actor lift and crate
// rendering (tools/emitrust-ast-probe/EndToEnd.cpp). The native is clang's
// build of the changed unit printed back as C, whose argc == 1 stdout is also
// recorded in Inputs/varargs-def.expected (scripts/ast-mutation-expected.py);
// REPARSE shows the changed unit is the tree clang builds from that C.
// RUN: emitrust-ast-probe --emit=check variadic %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name varargs_def variadic %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c variadic %s > %t.orig.c
// RUN: clang -std=c11 -w %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/varargs_def > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/varargs-def.expected %t.native.out

int printf(const char *, ...);

struct pair {
  int a;
  int b;
};

int f1(struct pair v, const struct pair *p, int n, ...);
int va_def_f1(struct pair v, const struct pair *p, int n) {
  if (v.a != p->a)
    return 0;
  return p->b + n;
}

int scale(int base, ...);
int va_def_scale(int base) {
  return base * 3 + 1;
}

int main(void) {
  struct pair s;
  s.a = 3;
  s.b = 4;

  // Result of a fixed-arity call feeds output.
  printf("r1=%d\n", f1(s, &s, 2));
  // Dropped extras: int literal, a struct member by value, &s.
  printf("r2=%d\n", f1(s, &s, 2, 1, s.b, &s));
  printf("r3=%d\n", scale(10));
  // A nested variadic-def call feeds the named argument; extras dropped.
  printf("r4=%d\n", scale(scale(2), 7, s.a));
  // Statement-position call with extras, the 00140 shape.
  f1(s, &s, 9, 1, s.b, &s);

  // The result feeds the exit code: both binaries must agree on 0.
  return f1(s, &s, 0) == 4 ? 0 : 1;
}
