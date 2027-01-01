// REQUIRES: cargo
// FR-296: std::array<T, N>::fill(v) on a scalar element type is the Rust
// slice method `fill(v)`, which writes `v` to all N elements exactly as
// std::array::fill does. Pinned three ways: the import (one
// `emitrust.method_call "fill"` on the array place), the emitted Rust, and
// the crate's stdout diffed byte for byte against clang++ -std=c++23 (every
// element is written before the fill with a value different from the
// filled one, so a fill that skips an element shows as a diff). A
// non-scalar element (a struct) is a located refusal. A class whose
// std::array member the constructor does not name (Sema's implicit trivial
// default construction, which initializes nothing, like an omitted C array
// member) fills it in the constructor body.
// RUN: emitrust-import-c %s | FileCheck %s --check-prefix=IR
// RUN: emitrust-cc --emit=rust %s | FileCheck %s --check-prefix=RUST
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/stl_array_fill > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: not emitrust-import-c %S/Inputs/stl-array-fill/struct-element.cpp 2>&1 | FileCheck %s --check-prefix=STRUCT
// STRUCT: struct-element.cpp:11:34: error: unsupported: std::array::fill of a non-scalar element

#include <array>
#include <print>

struct Ring {
  std::array<int, 4> data;
  int head;
};

// IR-LABEL: func.func @reset
// IR: emitrust.method_call %{{.*}}["fill"] (%{{.*}}) : (!emitrust.lvalue<!emitrust.array<4xi32>>, i32) -> ()
// RUST-LABEL: fn reset(
// RUST: .fill(
void reset(Ring *r, int value) {
  r->data.fill(value);
  r->head = 0;
}

int sum(const Ring *r) {
  return r->data[0] + r->data[1] + r->data[2] + r->data[3];
}

class Bins {
public:
  Bins() { counts_.fill(5); }
  void add(int i) { counts_[i] = counts_[i] + 1; }
  int get(int i) const { return counts_[i]; }

private:
  std::array<int, 3> counts_;
};

int main() {
  Bins bins;
  bins.add(2);
  std::println("{} {} {}", bins.get(0), bins.get(1), bins.get(2));

  Ring r;
  r.data[0] = 1;
  r.data[1] = 2;
  r.data[2] = 3;
  r.data[3] = 4;
  r.head = 3;
  std::println("{} {}", sum(&r), r.head);
  reset(&r, 9);
  std::println("{} {} {}", sum(&r), r.data[3], r.head);

  std::array<double, 3> d = {0.5, 1.5, 2.5};
  d.fill(-0.25);
  std::println("{:.2f} {:.2f} {:.2f}", d[0], d[1], d[2]);

  std::array<unsigned char, 2> b = {1, 2};
  b.fill(200);
  std::println("{} {}", static_cast<int>(b[0]), static_cast<int>(b[1]));

  std::array<bool, 2> flags = {false, true};
  flags.fill(true);
  std::println("{} {}", static_cast<int>(flags[0]), static_cast<int>(flags[1]));
  return 0;
}
