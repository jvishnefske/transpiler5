// RUN: emitrust-import-c %S/Inputs/cpp-structured-bindings/positive.cpp | FileCheck %s
// RUN: not emitrust-import-c %S/Inputs/cpp-structured-bindings/by-reference.cpp 2>&1 | FileCheck %s --check-prefix=BYREF
// RUN: not emitrust-import-c %S/Inputs/cpp-structured-bindings/tuple-protocol.cpp 2>&1 | FileCheck %s --check-prefix=TUPLEPROTO
// W2.9: BY-VALUE structured bindings desugar to an anonymous holding copy
// plus one ordinary scalar local per binding (each binding IS a member of
// the hidden copy nothing else can alias, so separate locals differ only
// in address identity, which the subset cannot observe). Pins: the
// holding place assigned the whole source value, each binding local
// initialized from the zipped member (struct/pair) or element
// (std::array), and the two rejections whose desugar would MISCOMPILE if
// accepted: the reference form (`auto &[..]` aliases the SOURCE — writes
// through a per-binding copy would be lost) and a user type binding
// through a custom tuple-like protocol (clang binds via get<i> calls, not
// the zipped fields).

// Input file Inputs/cpp-structured-bindings/positive.cpp.
// CHECK-LABEL: func.func @over_struct
// CHECK: %[[SRC:.*]] = emitrust.load %{{.*}} : (!emitrust.lvalue<!emitrust.struct<"Dim">>) -> !emitrust.struct<"Dim">
// CHECK: %[[HOLD:.*]] = emitrust.variable : !emitrust.lvalue<!emitrust.struct<"Dim">>
// CHECK: emitrust.assign %[[HOLD]] = %[[SRC]]
// CHECK: %[[WM:.*]] = emitrust.member %[[HOLD]]["w"]
// CHECK: %[[WV:.*]] = emitrust.load %[[WM]]
// CHECK: %[[W:.*]] = emitrust.variable named "w" : !emitrust.lvalue<i32>
// CHECK: emitrust.assign %[[W]] = %[[WV]]
// CHECK: %[[HM:.*]] = emitrust.member %[[HOLD]]["h"]
// CHECK: emitrust.variable named "h"
// CHECK-LABEL: func.func @over_pair
// CHECK: %[[PHOLD:.*]] = emitrust.variable : !emitrust.lvalue<!emitrust.struct<"Pair_i32_i32">>
// CHECK: emitrust.member %[[PHOLD]]["first"]
// CHECK: emitrust.variable named "q"
// CHECK: emitrust.member %[[PHOLD]]["second"]
// CHECK: emitrust.variable named "r"
// CHECK-LABEL: func.func @over_array
// CHECK: %[[AHOLD:.*]] = emitrust.variable : !emitrust.lvalue<!emitrust.array<3xi32>>
// CHECK: %[[I0:.*]] = arith.constant 0 : index
// CHECK: emitrust.subscript %[[AHOLD]][%[[I0]]]
// CHECK: emitrust.variable named "x"
// CHECK: emitrust.subscript %[[AHOLD]]
// CHECK: emitrust.variable named "y"
// CHECK: emitrust.subscript %[[AHOLD]]
// CHECK: emitrust.variable named "z"

// Input file Inputs/cpp-structured-bindings/by-reference.cpp.
// BYREF: by-reference.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: structured binding by reference

// Input file Inputs/cpp-structured-bindings/tuple-protocol.cpp.
// TUPLEPROTO: tuple-protocol.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported top-level declaration
