#include "limits_local.h"

int offset(int x) { return x + OFFSET + BUMP; }

// CHECK-DAG: func.func @scaled
// CHECK-DAG: func.func @offset
// CHECK-DAG: func.func @c_main
// The surviving -D macros are visible as the constants they expand to.
// CHECK-DAG: arith.constant 7
// CHECK-DAG: arith.constant 5
