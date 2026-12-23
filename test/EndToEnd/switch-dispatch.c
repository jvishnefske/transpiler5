// REQUIRES: cargo
// Differential test for the dispatch switch lowering (CTS-S2): switch
// bodies that are not plain compound statements and case labels nested
// inside inner statements. Covers Duff's device (jump into a do-while
// body) swept over data-dependent trip counts and every residue entry
// point, case labels inside both arms of an if, a non-compound switch
// body, statements ahead of an inner label that the dispatch jumps past,
// negative and INT_MIN/INT_MAX boundary case values swept over all cases
// plus no-match values on both sides (FR-25), and break/fall-through interleaving under
// the dispatch. Byte-identical stdout and exit codes against the
// clang-built native binary are required.
//
// The five functions' case labels sit below their switch bodies (Duff's copy loop, both arms of an if, after statements in a block, inside a for body whose variable is declared ahead of the switch), or ARE the body (noncompound's two label-only switches). Static analysis reports those bodies in
// every C spelling (c:S916, c:S3562, c:S1301, c:S5955), so this file is the program's Sonar-clean
// TWIN and emitrust-ast-probe's `dispatch-shapes` mutation
// (tools/emitrust-ast-probe/EndToEndCases.cpp) makes the original in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose stdout is
// also recorded in Inputs/switch-dispatch.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function is
// the tree clang builds from its C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust dispatch-shapes %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check dispatch-shapes %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name switch_dispatch dispatch-shapes %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c dispatch-shapes %s > %t.orig.c
// RUN: clang -std=c11 -Werror=implicit-fallthrough %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/switch_dispatch > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/switch-dispatch.expected %t.native.out

int printf(const char *, ...);

/* Twin: the mutation sinks `case 7:` .. `case 1:` into the copy loop, one
   per section after the first, and drops the stand-in arms. */
int duff_copy(int count) {
  int from[24];
  int to[24];
  int sum = 0;
  int n;
  int i;
  for (i = 0; i < 24; i++) {
    from[i] = i * 3 + 1;
    to[i] = 0;
  }
  i = 0;
  n = (count + 7) / 8;
  switch (count % 8) {
  case 0:
    do {
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
      to[i] = from[i];
      i = i + 1;
    } while (--n > 0);
    break;
  case 1:
    printf("stand-in\n");
    break;
  default:
    printf("stand-in default\n");
    break;
  }
  for (i = 0; i < 24; i++)
    sum = sum + to[i];
  return sum;
}

/* Twin: the mutation puts `case -1:` and `case 2:` at the head of the two
   arms of the if. */
int case_in_if(int x, int f) {
  int r = 0;
  switch (x) {
  case 0:
    if (f) {
      r = r + 5;
    } else {
      r = r + 6;
    }
    r = r + 100;
    break;
  case (-2147483647 - 1):
    r = 1000;
    break;
  case 2147483647:
    r = 2000;
    break;
  default:
    r = 9999;
  }
  return r;
}

/* Twin: the mutation turns this into two switches whose bodies are a lone
   label each, `case 3: return 7;` and `default: return x + 40;`. */
int noncompound(int x) {
  if (x == 3)
    return 7;
  return x + 40;
}

/* Statements ahead of an inner case label: the nested block is entered at
   `case 3`, runs the statements before `case 1` and leaves by `return`
   before reaching that label, while `case 1` jumps past them into the
   middle of the block. (A truly unreachable prefix before the first label
   is pinned at the importer level by test/Import/AST/switch-dispatch.test;
   here every statement runs for some input.) Twin: the mutation moves
   `case 1:` to the end of case 3's block and drops the stand-in default. */
int dead_prefix(int x) {
  switch (x) {
  case 3: {
    x = 55;
    return x + 1;
  }
  case 1:
    return x + 500;
  case 2:
    return 600;
  default:
    break;
  }
  return x;
}

/* Twin: the mutation declares `k` ahead of the switch (entering the loop
   body at case 5 skips the for's init) and puts `case 5:` in front of the
   loop body's last statement, dropping the stand-in arm. The `break` binds
   to the for, not the switch. */
int case_in_loop_break(int x) {
  int r = 0;
  switch (x) {
  case 0:
    for (int k = 0; k < 10; k++) {
      if (k == 4)
        break;
      r = r + 1;
    }
    r = r + 20;
    break;
  case 5:
    r = 1;
    break;
  default:
    r = 300;
  }
  return r;
}

int main(void) {
  /* Duff's device: every entry residue and short data-dependent trip
     counts, including a full multiple of 8. */
  for (int c = 1; c <= 24; c++)
    printf("duff %d -> %d\n", c, duff_copy(c));
  /* All cases plus a no-match value on both sides, both if arms. */
  for (int f = 0; f <= 1; f++) {
    printf("if %d %d -> %d\n", 0, f, case_in_if(0, f));
    printf("if %d %d -> %d\n", -1, f, case_in_if(-1, f));
    printf("if %d %d -> %d\n", 2, f, case_in_if(2, f));
    printf("if %d %d -> %d\n", -2147483647 - 1, f,
           case_in_if(-2147483647 - 1, f));
    printf("if %d %d -> %d\n", 2147483647, f, case_in_if(2147483647, f));
    printf("if %d %d -> %d\n", 3, f, case_in_if(3, f));
    printf("if %d %d -> %d\n", -7, f, case_in_if(-7, f));
  }
  for (int c = -1; c <= 4; c++)
    printf("nc %d -> %d\n", c, noncompound(c));
  for (int c = 0; c <= 3; c++)
    printf("dp %d -> %d\n", c, dead_prefix(c));
  printf("lb %d -> %d\n", 0, case_in_loop_break(0));
  printf("lb %d -> %d\n", 5, case_in_loop_break(5));
  printf("lb %d -> %d\n", 6, case_in_loop_break(6));
  return 0;
}
