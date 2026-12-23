// REQUIRES: cargo
// FR-166 phase 2, the C++ side: a FIXED `unsigned int` underlying type may
// now carry enumerators across the whole u32 range.
//
// The importer's enumerator range gate is shared by C and C++, so opening
// it from `isInt<32>` to `isUInt<32>` for an unsigned underlying type opens
// `enum class Big : unsigned int { VMAX = 4294967295u }` at the same
// moment it opens the C shapes. That is a real widening of the admitted
// language, so it needs its own byte-diff rather than an argument by
// analogy: C++ reaches the enum-to-integer conversion through a DIFFERENT
// seam from C. C17 6.4.4.3 types an enumeration constant `int` (which is
// what FR-169 phase C had to fix), while in C++ an enumerator reference
// HAS the enum type and every conversion out of it is an explicit
// `static_cast`/IntegralCast node instead.
//
// The load-bearing columns are the `%lu` ones: 4294967295 widened through a
// lost signedness prints 18446744073709551615, which compiles perfectly and
// is invisible to `cargo build`. Scoped and unscoped run side by side, and
// `argc` picks the value so no constant fold can hide it.
//
// Un is the UNSCOPED enum beside the scoped Big and Sg. Static analysis asks for `enum class` in
// every spelling of an unscoped enum (cpp:S3642), so this file is the
// program's Sonar-clean TWIN, with scoped enums and qualified enumerators,
// and emitrust-ast-probe's `unscoped-u32` mutation unscopes them in the parsed clang
// AST: the declaration (and, where the original names no underlying type,
// the integer type, promotion type and enumerator values Sema gives an
// unfixed enum), every enumerator reference, and the integral promotion of
// every operand of the enum's type. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang++'s build of
// the changed unit printed back as C++, whose first run's stdout is also
// recorded in Inputs/cpp-enum-u32-fixed-underlying.expected (scripts/ast-mutation-expected.py). PARITY
// shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function
// and enum is what clang builds from the printed C++; ORIGINAL pins the
// unscoped declarations.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust unscoped-u32 %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check unscoped-u32 %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c unscoped-u32 %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: enum Un : unsigned int {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_enum_u32_fixed_underlying unscoped-u32 %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c unscoped-u32 %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.n0.out && %t.crate/target/release/cpp_enum_u32_fixed_underlying > %t.r0.out
// RUN: diff %t.n0.out %t.r0.out
// RUN: diff %S/Inputs/cpp-enum-u32-fixed-underlying.expected %t.n0.out
// RUN: %t.native a > %t.n1.out && %t.crate/target/release/cpp_enum_u32_fixed_underlying a > %t.r1.out
// RUN: diff %t.n1.out %t.r1.out
// RUN: %t.native a b > %t.n2.out && %t.crate/target/release/cpp_enum_u32_fixed_underlying a b > %t.r2.out
// RUN: diff %t.n2.out %t.r2.out
// RUN: %t.native a b c > %t.n3.out && %t.crate/target/release/cpp_enum_u32_fixed_underlying a b c > %t.r3.out
// RUN: diff %t.n3.out %t.r3.out

#include <array>
#include <print>
#include <utility>

enum class Big : unsigned int { V0 = 1, VMID = 2147483648u, VMAX = 4294967295u };
enum class Un : unsigned int { U0 = 1, UMID = 2147483648u, UMAX = 4294967295u };
/* A fixed SIGNED underlying type keeps the i32 bound and must not move. */
enum class Sg : int { S0 = 1, SMAX = 2147483647 };

int main(int argc, char **argv) {
  using enum Big;
  std::array<unsigned, 4> seeds = {1U, 2147483648U, 4294967295U, 7U};
  unsigned s = seeds[(argc - 1) & 3];
  auto b = static_cast<Big>(s);
  auto u = static_cast<Un>(s);
  auto g = static_cast<Sg>(static_cast<int>(s));

  std::println("b: {} {} {}", std::to_underlying(b),
         static_cast<unsigned long>(std::to_underlying(b)),
         static_cast<int>(std::to_underlying(b)));
  std::println("k: {} {}", std::to_underlying(VMAX),
         static_cast<unsigned long>(std::to_underlying(VMAX)));
  std::println("u: {} {} {}", std::to_underlying(u),
         static_cast<unsigned long>(std::to_underlying(u)),
         static_cast<int>(std::to_underlying(u)));
  std::println("uk: {} {}", std::to_underlying(Un::UMAX),
         static_cast<unsigned long>(std::to_underlying(Un::UMAX)));
  std::println("g: {} {} {}", std::to_underlying(g),
         static_cast<long>(std::to_underlying(g)),
         static_cast<unsigned>(std::to_underlying(Sg::SMAX)));
  std::println("c: {} {} {}", static_cast<int>(b == VMAX), static_cast<int>(u > Un::UMID), static_cast<int>(g == Sg::SMAX));
  return 0;
}
