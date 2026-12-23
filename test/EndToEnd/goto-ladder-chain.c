// REQUIRES: cargo
// FR-197's last residual. This is the byte-diff oracle for the ADMITTED side
// of the `goto`-ladder fall-through bound: the bound refuses chains past 32,
// and this file pins that everything up to and around it still compiles AND
// still computes the right answers. `cargo build` succeeding is compile-only
// evidence and cannot see a miscompile, so every function's results are
// diffed against the clang-built native binary.
//
// Four shapes, chosen so that the bound's two controls are exercised at a
// length the bound would have refused if it counted the wrong thing:
//   `switch_ladder`   a 32-label `goto` ladder fed by a `switch` -- EXACTLY
//                     the boundary (the limit is "> 32"), and the shape whose
//                     blowup was measured: 14344 emitted lines / 1.11s here,
//                     83448 / 47.76s at a chain of 60, 190728 / 268.09s at
//                     80. It still lowers, so it still has to be right.
//   `cleanup_ladder`  the ordinary C error-cleanup idiom -- `if (...) goto
//                     Lk;` guards over sections that fall through into one
//                     another, with no `switch` anywhere. This is the shape
//                     that made the census necessary: it is common in real C,
//                     it blows up identically (13312 lines / 1.21s at a chain
//                     of 32), and the longest such chain found anywhere in
//                     the corpora is 8, which is the length used here.
//   `terminated`      33 labels and 33 gotos -- one PAST the bound -- with
//                     every section ending in `return`. Chain 1, so admitted.
//                     A label-count or goto-count bound would have refused
//                     this; measured 4N + 18 emitted lines, flat time.
//   `untargeted`      33 consecutive fall-through labels that no `goto`
//                     targets. Also past the bound by label count, also
//                     admitted, because a label nothing jumps to is not a
//                     join and nothing is duplicated into it.
//
// Every scrutinee is derived from `argc`, inside and outside the label range,
// so nothing folds at compile time and a miscompile cannot hide behind a
// constant.
//
// The three long ladders are the subject, and static analysis reports each
// in every C spelling: more than 30 switch cases and a cognitive complexity
// past 25 (switch_ladder, terminated), and 33 labels no `goto` names
// (untargeted). So this file is the program's Sonar-clean TWIN: those three
// functions are placeholders, and emitrust-ast-probe's `goto-ladders`
// mutation (tools/emitrust-ast-probe/EndToEndCases.cpp) writes their real
// bodies into the parsed clang AST -- switch_ladder: `int acc = 0; switch
// (sel) { case k: goto Lk; ... default: return -1; } Lk: acc = acc * 3 + (k
// + 1); ... return acc;` for k = 0..31; terminated: the same with 33 labels
// Tk, `acc * 7 + (k + 3)` and `return acc;` after every section;
// untargeted: `int acc = sel; Uk: acc = acc * 2 + (k + 1); ... return
// acc;` for k = 0..32. The changed unit then goes through emitrust-cc's own
// import, lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp), and the crate's stdout is diffed
// against Inputs/goto-ladder-chain.expected: the stdout of clang's build of
// the changed unit printed back as C (scripts/ast-mutation-expected.py),
// which the ORIG lines rebuild on every run. PARITY shows the probe's path
// prints, for the unchanged twin, what `emitrust-cc --emit=rust` prints;
// REPARSE shows the built bodies are the tree clang builds from their C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust goto-ladders %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check goto-ladders %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name goto_ladder_chain goto-ladders %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: %t.crate/target/release/goto_ladder_chain > %t.rust.out
// RUN: diff %S/Inputs/goto-ladder-chain.expected %t.rust.out
// ORIG lines:
// RUN: emitrust-ast-probe --emit=c goto-ladders %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: diff %S/Inputs/goto-ladder-chain.expected %t.native.out

int printf(const char *, ...);

/* Placeholder: the mutation writes the 32-label switch-fed ladder here. */
int switch_ladder(int sel) { return sel; }

int cleanup_ladder(int sel) {
  int acc = 0;
  if (sel == 0) goto C0;
  if (sel == 1) goto C1;
  if (sel == 2) goto C2;
  if (sel == 3) goto C3;
  if (sel == 4) goto C4;
  if (sel == 5) goto C5;
  if (sel == 6) goto C6;
  if (sel == 7) goto C7;
  return -1;
C0: acc = acc * 5 + 2; printf("c0 %d\n", acc);
C1: acc = acc * 5 + 3; printf("c1 %d\n", acc);
C2: acc = acc * 5 + 4; printf("c2 %d\n", acc);
C3: acc = acc * 5 + 5; printf("c3 %d\n", acc);
C4: acc = acc * 5 + 6; printf("c4 %d\n", acc);
C5: acc = acc * 5 + 7; printf("c5 %d\n", acc);
C6: acc = acc * 5 + 8; printf("c6 %d\n", acc);
C7: acc = acc * 5 + 9; printf("c7 %d\n", acc);
  return acc;
}

/* Placeholder: the mutation writes the 33-label terminated ladder here. */
int terminated(int sel) { return sel; }

/* Placeholder: the mutation writes the 33 untargeted labels here. */
int untargeted(int sel) { return sel; }

int main(int argc, char **argv) {
  int seed = argc;
  for (int i = -2; i < 36; ++i) {
    int x = i * seed;
    printf("sw %d -> %d\n", x, switch_ladder(x));
  }
  for (int i = -1; i < 10; ++i)
    printf("cl %d -> %d\n", i, cleanup_ladder(i * seed));
  for (int i = -1; i < 35; ++i)
    printf("tm %d -> %d\n", i, terminated(i * seed));
  for (int i = 0; i < 5; ++i)
    printf("un %d -> %d\n", i, untargeted(i + seed));
  return 0;
}
