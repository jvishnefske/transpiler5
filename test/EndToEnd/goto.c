// REQUIRES: cargo
// Differential test for C99-33 goto support across the adversarial CFG
// shapes: a goto jumping over an initialization (the variable place must be
// hoisted so the post-label assignment still dominates; the jump is taken on
// one call and not on the other, so both the skipping and the initializing
// path run), a goto escaping two
// nested loops, a label at the very end of a function, a backward goto that
// forms a loop, and a goto into a loop body (irreducible CFG, structured by
// the lift-cf-to-scf multiplexer). Byte-identical stdout and exit codes
// against the clang-built native binary are required.
//
// The backward gotos (backward_loop, chained_labels), the jump into a while body (into_loop) and the label chain with two labels no goto names are the subject. Static analysis reports those in every C
// spelling (c:S999, c:S1909, c:S1065), so this file is the program's Sonar-clean TWIN and
// emitrust-ast-probe's `goto-shapes` mutation
// (tools/emitrust-ast-probe/EndToEndCases.cpp) makes the original in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose stdout is
// also recorded in Inputs/goto.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function is
// the tree clang builds from its C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust goto-shapes %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check goto-shapes %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name goto goto-shapes %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c goto-shapes %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/goto > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/goto.expected %t.native.out

int printf(const char *, ...);

int skip_init(int jump) {
  if (jump)
    goto skip;
  unsigned u = 9u;
skip:
  u = 3u;
  return (int)u;
}

int escape_nested(int limit) {
  int hits = 0;
  for (int i = 0; i < 10; i = i + 1) {
    for (int j = 0; j < 10; j = j + 1) {
      hits = hits + 1;
      if (hits == limit)
        goto done;
    }
  }
done:
  return hits;
}

void label_at_end(int x) {
  if (x > 2)
    goto out;
  printf("label_at_end: small %d\n", x);
out:;
}

/* Twin: the mutation turns the do-while into `top: ...; if (n > 0) goto
   top;`, the backward goto. */
int backward_loop(int n) {
  int acc = 0;
  do {
    acc = acc + n;
    n = n - 1;
  } while (n > 0);
  return acc;
}

/* Twin: the mutation puts `goto inside;` ahead of the while and the label
   `inside:` on the loop body's first statement. */
int into_loop(void) {
  int i = 0;
  int n = 0;
  while (i < 5) {
    n = n + 2;
    i = i + 1;
  }
  return n;
}

/* Twin: the mutation writes `start: goto next; success: return 42; next:
   foo: goto success;` here (two labels no goto names, a backward goto). */
int chained_labels(void) { return 42; }

int main(void) {
  printf("skip_init=%d %d\n", skip_init(1), skip_init(0));
  printf("escape_nested(24)=%d\n", escape_nested(24));
  printf("escape_nested(1000)=%d\n", escape_nested(1000));
  label_at_end(1);
  label_at_end(7);
  printf("backward_loop(5)=%d\n", backward_loop(5));
  printf("into_loop=%d\n", into_loop());
  printf("chained_labels=%d\n", chained_labels());
  return 0;
}
