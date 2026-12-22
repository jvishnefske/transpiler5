// RUN: emitrust-import-c %s | FileCheck %s

// FR-293: a std::print / std::println argument that is a scalar GLVALUE
// other than a plain variable (a std::array or std::vector element, a
// member reached through a pointer or a reference, a `*p`) binds to the
// forwarding reference with NO read in clang's AST, where the same printf
// argument arrives under a CK_LValueToRValue cast. Before FR-293 such an
// argument reached the rvalue lowering bare and was refused ("operator call
// receiver is not a recognized STL type" for `a[1]`). Pins that each one is
// read exactly as printf's argument is read: the place, then one
// `emitrust.load`, in argument order, feeding one `println!`. The
// byte-for-byte half is Cpp17Suite 00401/00402 (std::array elements).

#include <array>
#include <print>
#include <vector>

struct Point {
  int x;
  double y;
};

// CHECK-LABEL: func.func @elements
// CHECK: %[[AP:.*]] = emitrust.subscript %{{.*}}[%{{.*}}] : (!emitrust.lvalue<!emitrust.array<3xi32>>, ui64) -> !emitrust.lvalue<i32>
// CHECK: %[[AV:.*]] = emitrust.load %[[AP]] : (!emitrust.lvalue<i32>) -> i32
// CHECK: %[[VP:.*]] = emitrust.subscript %{{.*}}[%{{.*}}] : (!emitrust.lvalue<!emitrust.opaque<"Vec<i64>">>, ui64) -> !emitrust.lvalue<i64>
// CHECK: %[[VV:.*]] = emitrust.load %[[VP]] : (!emitrust.lvalue<i64>) -> i64
// CHECK: emitrust.call_opaque "println!"(%[[AV]], %[[VV]]) {args = ["{} {}", 0 : index, 1 : index]}
void elements(const std::array<int, 3> &a, const std::vector<long> &v) {
  std::println("{} {}", a[1], v[0]);
}

// CHECK-LABEL: func.func @members
// CHECK: %[[XP:.*]] = emitrust.member %{{.*}}["x"] : (!emitrust.lvalue<!emitrust.struct<"Point">>) -> !emitrust.lvalue<i32>
// CHECK: %[[XV:.*]] = emitrust.load %[[XP]] : (!emitrust.lvalue<i32>) -> i32
// CHECK: %[[YP:.*]] = emitrust.member %{{.*}}["y"] : (!emitrust.lvalue<!emitrust.struct<"Point">>) -> !emitrust.lvalue<f64>
// CHECK: %[[YV:.*]] = emitrust.load %[[YP]] : (!emitrust.lvalue<f64>) -> f64
// CHECK: %[[YS:.*]] = emitrust.call_opaque "__emitrust_fmt_float"(%[[YV]],
// CHECK: emitrust.call_opaque "println!"(%[[XV]], %[[YS]]) {args = ["{} {}", 0 : index, 1 : index]}
void members(const Point *p, const Point &q) {
  std::println("{} {:.2f}", p->x, q.y);
}

// CHECK-LABEL: func.func @deref
// CHECK: %[[NP:.*]] = emitrust.deref %{{.*}} : (!emitrust.mut_ref<i32>) -> !emitrust.lvalue<i32>
// CHECK: %[[NV:.*]] = emitrust.load %[[NP]] : (!emitrust.lvalue<i32>) -> i32
// CHECK: emitrust.call_opaque "println!"(%[[NV]]) {args = ["{}", 0 : index]}
void deref(const int *n) { std::println("{}", *n); }
