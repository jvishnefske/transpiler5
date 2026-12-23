// FR-61f-9, a CRASH REGRESSION from the FR-61f-6 aggregate widening, and the
// exact "latent shield removed" shape FR-61f-4 warned about.
//
// `va_list` is `struct __va_list_tag[1]` on the SysV ABI -- a ConstantArrayType
// -- so once the body whitelist admitted an array of ANY element type, a body
// walking a `va_list` became range-eligible. But `va_arg` lowers to control
// flow of its own (the register-save-area walk), which cannot live in the
// single-block `emitrust.for` region: the result was a SEGFAULT inside MLIR's
// `verifyNSuccessors`, not a located diagnostic.
//
// It was latent at the commit that introduced it. The one corpus instance,
// test/EndToEnd/actor-lift-variadic.c, accumulates into a GLOBAL, and globals
// were still rejected earlier in the clause chain -- so the whole suite stayed
// green over a compiler that crashed on this file, which differs from that one
// only in accumulating into a LOCAL. Spiking the globals remainder removed the
// shield and the crash surfaced immediately.
//
// Two fences, deliberately both: `blocksRangeForLift` refuses `VAArgExpr`
// (a statement about the EXPRESSION -- the hazard is the walk), and the body
// whitelist refuses the `va_list` TYPE (a statement about the VARIABLE, which
// also covers `va_start`/`va_end` naming `ap`).
//
// REQUIRES: cargo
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
// recorded in Inputs/range-for-va-arg.expected (scripts/ast-mutation-expected.py);
// REPARSE shows the changed unit is the tree clang builds from that C.
// RUN: emitrust-ast-probe --emit=check variadic %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name range_for_va_arg variadic %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c variadic %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/range_for_va_arg > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/range-for-va-arg.expected %t.native.out
//
// RUN: emitrust-ast-probe --emit=rust variadic %s | FileCheck %s

int printf(const char *, ...);
typedef __builtin_va_list va_list;

// The crashing shape: a LOCAL accumulator, so nothing else in the body
// rejects first and the `va_list` fence is the only thing standing.
// CHECK-LABEL: fn addall
// CHECK-NOT:     for {{.*}} in
void va_start_of(__builtin_va_list ap, ...);
int addall(int n, ...);
int va_def_addall(int n) {
  va_list ap;
  int total = 0;
  va_start_of(ap, n);
  for (int i = 0; i < n; ++i)
    total += __builtin_va_arg(ap, int);
  __builtin_va_end(ap);
  return total;
}

// An ordinary array in the body still lifts: the fence is on `va_list`, not
// on arrays, so FR-61f-6 is not walked back.
// CHECK-LABEL: fn plain_array
// CHECK:         for {{i|_i}} in 0i32..
int plain_array(int n) {
  int a[8];
  int s = 0;
  for (int i = 0; i < 8; i++)
    a[i] = i * 3;
  for (int i = 0; i < n; i++)
    s += a[i & 7];
  return s;
}

int main(void) {
  printf("t=%d\n", addall(3, 4, 5, 6));
  printf("p=%d\n", plain_array(7));
  return 0;
}
