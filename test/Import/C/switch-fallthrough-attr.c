// RUN: emitrust-import-c %s > %t.annotated.mlir
// RUN: sed '/__attribute__((fallthrough));/d' %s > %t.twin.c
// RUN: emitrust-import-c %t.twin.c > %t.twin.mlir
// RUN: diff %t.twin.mlir %t.annotated.mlir
// RUN: FileCheck %S/Inputs/switch-fallthrough-attr.c.checks < %t.annotated.mlir

// FR-287 pins that an explicit fall-through annotation,
// `__attribute__((fallthrough));`, is ACCEPTED by the C importer and lowered
// exactly like the bare null statement it wraps.
//
// clang parses the annotation as an `AttributedStmt` holding only a
// `FallThroughAttr` over a `NullStmt`; before FR-287 the importer refused it
// as "unsupported statement: AttributedStmt", so annotating an intentional
// fall-through (what -Wimplicit-fallthrough and Sonar's S128 ask for) made a
// translatable function untranslatable. The annotation has no run-time
// effect, so the invariant is the strongest one available: the importer's
// output for this file is BYTE-IDENTICAL to its output for the twin with
// every annotation line deleted (the `diff` above). The CHECK lines pin that
// each function was translated and kept the lowering its shape selects, so
// the identity cannot hold vacuously (two empty or two rejected outputs).
//
// The shapes:
//   `ladder`    -- FR-198's guarded ladder: every section falls into the
//                  next, so ONE cf.switch selects a section index and the
//                  sections run under a flat run of guards;
//   `mid_break` -- a `break` in a non-final section keeps the plain
//                  per-section cf.switch lowering;
//   `in_branch` -- the annotation ends one arm of an `if` inside a section
//                  whose other arm returns.

int ladder(int x) {
  int acc = 0;
  switch (x) {
  case 0:
    acc += 1;
    __attribute__((fallthrough));
  case 1:
    acc += 2;
    __attribute__((fallthrough));
  case 2:
    acc += 4;
    __attribute__((fallthrough));
  default:
    break;
  }
  return acc;
}

int mid_break(int x) {
  int acc = 0;
  switch (x) {
  case 0:
    acc += 1;
    break;
  case 1:
    acc += 2;
    __attribute__((fallthrough));
  case 2:
    acc += 4;
    __attribute__((fallthrough));
  default:
    acc += 8;
  }
  return acc;
}

int in_branch(int x, int c) {
  int acc = 0;
  switch (x) {
  case 0:
    if (c) {
      acc += 1;
      __attribute__((fallthrough));
    } else {
      return 7;
    }
  case 1:
    acc += 2;
    break;
  default:
    acc += 40;
    break;
  }
  return acc;
}
