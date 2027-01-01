// RUN: not emitrust-import-c %s 2>&1 | FileCheck %s

// FR-287 accepts exactly ONE statement attribute: the fall-through
// annotation over a null statement. This pins the other side of that line:
// any other attributed statement keeps the importer's located refusal,
// because its meaning (here `nomerge`, a code-generation constraint on the
// call) is not something the importer has checked it may drop.

int g_total = 0;
void bump(int x) { g_total += x; }

int caller(int x) {
  // CHECK: stmt-attribute-invalid.c:[[#@LINE+1]]:3: error: unsupported statement: AttributedStmt
  __attribute__((nomerge)) bump(x);
  return x;
}
