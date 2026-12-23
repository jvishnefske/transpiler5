// REQUIRES: cargo
// Differential test for the StmtExpr pack's expression shapes: macro-style
// min/max built from GNU statement expressions, a do { } while (0) macro
// wrapper whose body computes through a StmtExpr, nested StmtExprs
// (CLAMP expands MAXV inside its own StmtExpr), a StmtExpr in loop-carried
// arithmetic with data-dependent inputs, a label inside a StmtExpr
// targeted by a goto within the same StmtExpr, and a constant-condition
// ternary (through a configuration macro) whose dead arm never executes
// natively and is elided by the importer; the dead arm is itself defined
// (a division by a nonzero value), so nothing undefined is left for
// either side to stumble on. Byte-identical stdout and exit codes against the clang-built
// native binary are required.
//
// label_loop's backward goto to a label inside the statement expression is part of the subject. Static analysis reports those in every C
// spelling (c:S999), so this file is the program's Sonar-clean TWIN and
// emitrust-ast-probe's `stmt-expr-goto` mutation
// (tools/emitrust-ast-probe/EndToEndCases.cpp) makes the original in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose stdout is
// also recorded in Inputs/stmt-expr.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function is
// the tree clang builds from its C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust stmt-expr-goto %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check stmt-expr-goto %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name stmt_expr_e2e stmt-expr-goto %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c stmt-expr-goto %s > %t.orig.c
// RUN: clang -std=c11 -w %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/stmt_expr_e2e > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/stmt-expr.expected %t.native.out

extern int printf(const char *, ...);

#define SWAP_ADD(a, b) do { int _t = (a); (a) = (b); (b) = _t + 1; } while (0)
#define MAXV(a, b) ({ int _a = (a); int _b = (b); _a > _b ? _a : _b; })
#define MINV(a, b) ({ int _p = (a); int _q = (b); _p < _q ? _p : _q; })
#define CLAMP(x, lo, hi) ({ int _x = (x); MAXV(MINV(_x, (hi)), (lo)); })
#define STEP(v) do { (v) = (v) + ({ int _d = (v) / 2; _d + 1; }); } while (0)
/* A build-configuration switch: the ternary below is constant-conditioned
   through it, which is the shape the importer folds. */
#define PICK_MAX 1

static int accum(int n) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s += MAXV(i * 3 % 7, i);
  return s;
}

static int label_loop(int n) {
  /* Twin: the mutation turns the do-while into `again: ...; if (n > 0)
     goto again;`, a label inside the statement expression targeted by a
     goto within it. */
  int r = ({
    int acc = 0;
    do {
      acc = acc + n;
      n = n - 1;
    } while (n > 0);
    acc;
  });
  return r;
}

int main(void) {
  int x = 4;
  int y = 9;
  SWAP_ADD(x, y);
  printf("x=%d y=%d\n", x, y);
  printf("max=%d min=%d\n", MAXV(x + 1, y - 2), MINV(x - y, y));
  printf("clamp_lo=%d clamp_mid=%d clamp_hi=%d\n",
         CLAMP(x - 9, 3, 20), CLAMP(x + 1, 3, 20), CLAMP(x * y, 3, 20));
  STEP(x);
  STEP(x);
  printf("step=%d\n", x);
  printf("accum=%d\n", accum(9));
  printf("label=%d\n", label_loop(5));
  int z = PICK_MAX ? MAXV(x, y) : (x / y);
  printf("z=%d\n", z);
  printf("final=%d\n", MINV(z, 6));
  return 0;
}
