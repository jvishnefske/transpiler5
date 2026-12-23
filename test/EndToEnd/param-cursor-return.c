// REQUIRES: cargo
// FR-104 differential: returned cursors into a PARAMETER region,
// byte-diffed against the clang-built native binary (THE oracle for the
// relative-coordinate arithmetic). Seeds derive from argc so constant
// folding cannot hide a miscompile.
//
// lskip (verbatim inih ini_lskip shape, (char *) cast included): the
// callee walks a caller region and returns a cursor RELATIVE to its
// slice parameter; the caller re-slices its own region at
// argument-cursor + result. The adversarial cases this pins:
//   - the callee takes `const char *` but the CALLER writes through the
//     returned cursor (`*p = 'H'`) — C allows it, and it is sound in the
//     emitted Rust because the returned i64 carries no borrow (the
//     callee's borrow dies at the return);
//   - a second call at a NONZERO argument cursor (`lskip(p + 1)`), the
//     case that would miscompile if the caller forgot to add the
//     argument cursor back to the relative result.
// cpy (inih ini_strncpy0 shape): the rooted parameter is the FIRST of
// two slice parameters, pinning that the re-slice binds the region of
// the PROVEN parameter, not just "the first pointer argument".
//
// lskip is inih's `char *lskip(const char *s)` ending in the qualification-dropping `return (char *)s;`; the twin spells it with a `char *` parameter and `return s;`. Static analysis reports that construct in
// every C spelling (c:S859), so this file is the program's Sonar-clean
// TWIN and emitrust-ast-probe's `const-param-cursor` mutation makes the change in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose first run's
// stdout is also recorded in Inputs/param-cursor-return.expected
// (scripts/ast-mutation-expected.py). PARITY shows the probe's path prints,
// for the unchanged twin, what `emitrust-cc --emit=rust` prints; REPARSE
// shows the changed unit is the tree clang builds from its C; ORIGINAL pins
// the changed spelling.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust const-param-cursor %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check const-param-cursor %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c const-param-cursor %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: char *lskip(const char *s) {
// ORIGINAL: return (char *)s;
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name param_cursor_return const-param-cursor %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c const-param-cursor %s > %t.orig.c
// RUN: clang -std=c11 -w %t.orig.c -o %t.native
// RUN: %t.native 2>&1 > %t.native.out
// RUN: %t.crate/target/release/param_cursor_return > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/param-cursor-return.expected %t.native.out

int printf(const char *, ...);

char *lskip(char *s) {
  while (*s && *s <= ' ')
    s++;
  return s;
}

char *cpy(char *dest, const char *src, int size) {
  int i = 0;
  while (i < size - 1 && src[i]) {
    dest[i] = src[i];
    i = i + 1;
  }
  dest[i] = 0;
  return dest;
}

int main(int argc, char **argv) {
  char buf[16] = "   hello";
  /* argc-derived perturbation so nothing constant-folds */
  buf[1] = (char)(' ' + (argc - 1));
  char *p = lskip(buf);
  printf("first=%c idx=%d\n", *p, (int)(p - buf));
  /* caller writes through the returned cursor into its const-walked
     region */
  *p = 'H';
  printf("buf=%s\n", buf);
  /* call at a NONZERO cursor: relative-coordinate correctness */
  const char *q = lskip(p + 1);
  printf("q=%c idx=%d\n", *q, (int)(q - buf));
  char dst[8];
  const char *r = cpy(dst, q, 4 + (argc - 1));
  printf("dst=%s r0=%c\n", dst, *r);
  return 0;
}
