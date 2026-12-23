// RUN: emitrust-import-c %s | FileCheck %s

// A non-void function whose control reaches the closing brace. C11 6.9.1p12
// makes that defined as long as the caller never uses the missing value; the
// importer synthesizes a `return 0` (of the function's return type) at
// function finalization so the lowered function always yields a value.
// (Rust has no fall-off-the-end for value-returning functions, and the
// synthesized zero is only observable on executions that were undefined
// reads in C anyway.)
//
// Finalization keys on the importer's OWN control flow: a block left without
// a terminator at the end of the body gets the synthesized return. The
// importer does not model `_Noreturn`, so the block after a call to one is
// such a block. Each input below ends in that call, which keeps it defined on
// every path in C (the closing brace is never reached) while still driving
// the synthesized-return path.

_Noreturn void die(void);
int last_seen;

int falls_off(int x) {
  last_seen = x + 1;
  die();
}

// The body runs, then the synthesized zero is returned.
// CHECK-LABEL: func.func @falls_off
// CHECK: arith.addi
// CHECK: call @die
// CHECK: %[[Z:.*]] = arith.constant 0 : i32
// CHECK: return %[[Z]] : i32

int one_arm(int x) {
  if (x > 0)
    return 7;
  die();
}

// One arm returns explicitly; the fall-through arm gets the synthesized
// `return 0` on its own path.
// CHECK-LABEL: func.func @one_arm
// CHECK: cf.cond_br
// CHECK: %[[SEVEN:.*]] = arith.constant 7 : i32
// CHECK: return %[[SEVEN]] : i32
// CHECK: call @die
// CHECK: %[[Z2:.*]] = arith.constant 0 : i32
// CHECK: return %[[Z2]] : i32
