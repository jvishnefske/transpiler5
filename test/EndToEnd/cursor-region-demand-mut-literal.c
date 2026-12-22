// REQUIRES: cargo
// FR-153 fence R1, differentially: a cursor argument whose region is a
// STRING LITERAL's read-only backing, handed to a callee whose cursor
// base slot is MUTABLE.
//
// The ordinary mutable-slice-argument path already rematerializes a fresh
// non-const backing for exactly this case (writing through a pointer to a
// string literal is undefined behavior in C, so the per-call copy is
// unobservable to any defined program). The cursor-argument path never
// got it, so once the base slot could be mutable the caller reborrowed
// the shared `const` literal backing mutably and the emitted crate died
// with `error[E0596]: cannot borrow ... as mutable`.
//
// This pins the runtime half: the per-call copy must not change what the
// program prints. Stdout is byte-diffed against the clang-built native
// binary; seeds derive from argc so neither the cursor offset nor the
// bytes the callee reads can constant-fold.
//
// The subject is peek2's NON-const `char *`, unambiguously a mutable byte slice. Static analysis asks for that
// parameter to point to const (c:S995), so this file is the program's
// Sonar-clean TWIN, where it does, and emitrust-ast-probe's `mutable-peek2`
// mutation drops the pointee's const in the parsed clang AST (the
// declaration, every use, the function type, and the qualification
// conversion Sema put on each caller's argument). The changed unit goes
// through emitrust-cc's own import, lowering, actor lift and crate
// rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang's
// build of the changed unit printed back as C, whose argc == 1 stdout is
// also recorded in Inputs/cursor-region-demand-mut-literal.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows the changed unit is the
// tree clang builds from its C; ORIGINAL pins the changed signature.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust mutable-peek2 %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check mutable-peek2 %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c mutable-peek2 %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: static int peek2(char *s) {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cursor_region_demand_mut_literal mutable-peek2 %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c mutable-peek2 %s > %t.orig.c
// RUN: clang -std=c11 -w %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cursor_region_demand_mut_literal > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cursor-region-demand-mut-literal.expected %t.native.out

int printf(const char *, ...);

// A NON-const `char *` parameter: unambiguously a mutable byte slice.
static int peek2(const char *s) { return (int)s[0] + (int)s[1]; }

static int step2(char **p) {
  if (*p)
    return peek2(*p);
  return -1;
}

int main(int argc, char **argv) {
  /* A `char *` bound to a string literal: the region is the literal's
     read-only backing, which has no VarDecl base. */
  char *s = "ABC";
  s = s + (argc - 1);
  int v = step2(&s);
  printf("v=%d c=%c\n", v, *s);
  return 0;
}
