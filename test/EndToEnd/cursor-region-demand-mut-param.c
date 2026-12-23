// REQUIRES: cargo
// FR-153 differential: the cursor's region is a caller's SLICE PARAMETER,
// not a local array or a literal — the third region root the mutable
// cursor base has to reach, and an `error[E0596]` at HEAD like the other
// two.
//
// The chain here is two levels deep: `outer` receives a byte region as an
// ordinary slice parameter, opens a cursor local into it at an
// argc-derived offset, and passes that cursor to `step2`, which both
// forwards `*p` to a mutable-slice callee (the mutability demand) AND
// advances the cursor through `*p = *p + 1` (the write the caller must
// observe on return). Getting the base borrow right without getting the
// cursor writeback right would still print the wrong second column, so
// stdout is byte-diffed against the clang-built native binary rather than
// trusted to `cargo build`.
//
// The subject is peek2's NON-const `char *`, a mutable byte slice. Static analysis asks for that
// parameter to point to const (c:S995), so this file is the program's
// Sonar-clean TWIN, where it does, and emitrust-ast-probe's `mutable-peek2`
// mutation drops the pointee's const in the parsed clang AST (the
// declaration, every use, the function type, and the qualification
// conversion Sema put on each caller's argument). The changed unit goes
// through emitrust-cc's own import, lowering, actor lift and crate
// rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang's
// build of the changed unit printed back as C, whose argc == 1 stdout is
// also recorded in Inputs/cursor-region-demand-mut-param.expected (scripts/ast-mutation-expected.py).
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
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cursor_region_demand_mut_param mutable-peek2 %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c mutable-peek2 %s > %t.orig.c
// RUN: clang -std=c11 -w %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cursor_region_demand_mut_param > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cursor-region-demand-mut-param.expected %t.native.out

int printf(const char *, ...);

static int peek2(const char *s) { return (int)s[0]; }

static int step2(char **p) {
  int v = -1;
  if (*p)
    v = peek2(*p);
  *p = *p + 1;
  return v;
}

static void outer(char *base, int seed) {
  char *c = base + seed;
  int v = step2(&c);
  printf("v=%d c=%d\n", v, (int)*c);
}

int main(int argc, char **argv) {
  char b[5] = {'x', 'y', 'z', 'w', 0};
  outer(b, argc - 1);
  return 0;
}
