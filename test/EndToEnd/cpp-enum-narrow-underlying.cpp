// REQUIRES: cargo
// FR-113 C2 regression, for ALREADY-ADMITTED unscoped enums: a fixed narrow
// underlying type (`enum PT : unsigned char`) truncates conversions in C++,
// but the emitted open enum stores a fixed u32/i32, so on unpatched HEAD
// `static_cast<PT>(argc + 300)` printed 301 where the native binary prints
// 45 -- a measured pre-existing byte-diff MISCOMPILE, not a rejection. The
// importer now routes integer-to-enum conversions through an intermediate
// cast at the underlying width (`Pt(v as u8 as u32)`), for both unsigned
// (u8) and signed (i8, which must sign-extend back) underlying types. All
// values derive from argc so constant folding cannot hide the truncation.
//
// PT and SB are UNSCOPED enums with narrow fixed underlying types. Static analysis asks for `enum class` in
// every spelling of an unscoped enum (cpp:S3642), so this file is the
// program's Sonar-clean TWIN, with scoped enums and qualified enumerators,
// and emitrust-ast-probe's `narrow-enums` mutation unscopes them in the parsed clang
// AST: the declaration (and, where the original names no underlying type,
// the integer type, promotion type and enumerator values Sema gives an
// unfixed enum), every enumerator reference, and the integral promotion of
// every operand of the enum's type. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang++'s build of
// the changed unit printed back as C++, whose first run's stdout is also
// recorded in Inputs/cpp-enum-narrow-underlying.expected (scripts/ast-mutation-expected.py). PARITY
// shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function
// and enum is what clang builds from the printed C++; ORIGINAL pins the
// unscoped declarations.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust narrow-enums %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check narrow-enums %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c narrow-enums %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: enum PT : unsigned char {
// ORIGINAL: enum SB : signed char {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_enum_narrow_underlying narrow-enums %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c narrow-enums %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_enum_narrow_underlying > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-enum-narrow-underlying.expected %t.native.out

#include <print>
#include <utility>

enum class PT : unsigned char { A = 10, B = 45 };
enum class SB : signed char { SA = 1, SBB = 2 };

int main(int argc, char **argv) {
  auto p = static_cast<PT>(argc + 300); // 301 truncates to 45 via u8
  std::println("u8 {}", static_cast<int>(std::to_underlying(p)));
  auto q = static_cast<PT>(argc + 9); // in range: 10 == A
  std::println("u8in {} {}", static_cast<int>(std::to_underlying(q)), (int)(q == PT::A));
  auto s = static_cast<SB>(argc + 200); // 201 wraps to -55 via i8
  std::println("i8 {}", static_cast<int>(std::to_underlying(s)));
  auto t = static_cast<SB>(1 - argc - 130); // -130 wraps to 126 via i8
  std::println("i8b {}", static_cast<int>(std::to_underlying(t)));
  return 0;
}
