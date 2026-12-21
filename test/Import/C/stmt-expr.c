// RUN: emitrust-import-c %s | FileCheck %S/Inputs/stmt-expr.c.checks
// RUN: emitrust-import-c %s | emitrust-opt --mem2reg --canonicalize --lift-cf-to-scf --canonicalize | FileCheck %S/Inputs/stmt-expr.c.checks --check-prefix=SCF

// GNU statement expressions `({ ... })`. The body lowers as FLATTENED
// statements in the enclosing function — never as a walled-off region op —
// so labels inside a statement expression register with the same
// labelBlocks/goto dispatch machinery as any other label. The value of the
// StmtExpr is the last expression-statement's value, landed in a
// synthesized temp that the surrounding expression reads.
//
// Constant-condition ternaries elide the dead arm BEFORE lowering (after a
// live-label check; see stmt-expr-invalid.c for the goto-target edge), so
// a dead arm may contain constructs that would otherwise be rejected.

// This function is never lowered: calls to it must be elided along with
// the dead arms that contain them.
extern int side_effect(int);

// Compile-time configuration switches. The constant-condition shapes below
// spell their conditions through these macros -- the configuration-flag
// idiom real code uses for a constant condition -- so the source states the
// dead arm is intentional; the importer sees the same integer literal either
// way, and that literal is what drives the elision.
#define CONFIG_ON 1
#define CONFIG_OFF 0

int init_value(int x) {
  int a = ({ int t = x + 1; t * 2; });
  return a;
}

// The body statements run inline; the last expression's value transits a
// temp cell that the initializer reads. No region op is created.

int in_arith(int x) {
  int b = ({ x + 2; }) * 3 + ({ int u = x - 1; u; });
  return b;
}


int nested(int x) {
  int c = ({
    int u = ({ x + 1; });
    int v = ({ int w = u * 2; w + 3; });
    u + v;
  });
  return c;
}

// Nested statement expressions flatten recursively; each level's value
// lands in its own temp.

int const_ternary_live(int x) {
  // The condition is a compile-time constant: the dead arm (whose call has
  // no import and could never lower) is elided before lowering, and only
  // the live StmtExpr arm's code is emitted.
  int r = CONFIG_ON ? ({ int t = x + 3; t * 2; }) : side_effect(x);
  return r;
}


int const_ternary_dead_stmtexpr(int x) {
  // The dead arm is itself a StmtExpr containing an unimportable call; it
  // is elided wholesale, and only the live plain arm lowers.
  int r = CONFIG_OFF ? ({ side_effect(x); }) : x + 9;
  return r;
}


#define STEP(v) do { (v) = (v) + ({ int _d = (v) / 2; _d + 1; }); } while (0)

int macro_step(int x) {
  STEP(x);
  STEP(x);
  return x;
}

// The classic do { ... } while (0) macro wrapper around a StmtExpr: two
// expansions, each with its own flattened body.

int label_in_stmtexpr(int n) {
  int r = ({
    int acc = 0;
  again:
    acc = acc + n;
    n = n - 1;
    if (n > 0)
      goto again;
    acc;
  });
  return r;
}

// A label inside a StmtExpr registers with the ordinary labelBlocks
// dispatch: the backward goto is a plain cf.br to the label block (this is
// the 00213 within-StmtExpr shape). It must lower, not reject, and it
// lifts to a structured loop.

int dead_if_live_label(int i) {
  // A constant-false if whose arm holds a goto-targeted label must NOT be
  // silently elided: the arm's code stays reachable through the label and
  // keeps lowering fully (this compiles today; elision must not regress
  // it).
  if (0) {
  lab:
    i = i * 77;
    return i;
  }
  if (i > 2)
    goto lab;
  return i;
}


int discarded(int ret) {
  // A StmtExpr in statement position (the 00214 `bla` shape): its value is
  // discarded, and the constant-false if inside it (no labels) is elided —
  // including the declaration in the dead arm.
  ({
    if (CONFIG_OFF) {
      if (ret)
        ret = 99;
      int x = ret + 1;
      ret = x;
    }
    ret;
  });
  return ret;
}

