// REQUIRES: cargo
// FR-62 slice 4 (stage A) differential test, DEMOTION RULE 3: the plan
// roles `addall` as TOTAL's arm, but the importer monomorphizes the
// variadic definition per call site, so no `emitrust.func @addall` exists
// in the IR — a lift would delete a global the monomorph still reads. The
// pins: the demotion warning names the actor and the
// no-imported-function reason, the crate still builds in today's
// thread-local form, and the byte-diff against the clang native is green
// because the module is untouched (demotion is not an error).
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
// recorded in Inputs/actor-lift-variadic.expected (scripts/ast-mutation-expected.py);
// REPARSE shows the changed unit is the tree clang builds from that C.
// RUN: emitrust-ast-probe --emit=check variadic %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name actor_lift_variadic variadic %s 2> %t.err
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c variadic %s > %t.orig.c
// RUN: FileCheck %s < %t.err
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/actor_lift_variadic > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/actor-lift-variadic.expected %t.native.out
//
// CHECK: warning: actor plan: demoted TOTAL: plan function 'addall' has no imported function (variadic monomorphization or a recovered item)

int printf(const char *, ...);
typedef __builtin_va_list va_list;
int total;
void va_start_of(__builtin_va_list ap, ...);
int addall(int n, ...);
int va_def_addall(int n) {
  va_list ap;
  va_start_of(ap, n);
  for (int i = 0; i < n; ++i) total += __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return total;
}
int main(void) { printf("t=%d\n", addall(2, 3, 4)); return 0; }
