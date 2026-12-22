// REQUIRES: cargo
// FR-292: C++23 std::to_underlying(e) is defined as
// static_cast<std::underlying_type_t<E>>(e), and lowers through the same
// integral-cast path (byte-diff vs clang++ -std=c++23). Pins the underlying
// types std::uint8_t (an INTEGER to std::format, printed as a number), short
// (a negative enumerator) and long long, a value outside the declared
// enumerators (C++ keeps it), and the result both in arithmetic and as a
// std::println argument.
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp23_to_underlying > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
#include <cstdint>
#include <print>
#include <utility>

enum class Color : std::uint8_t { Red = 3, Green = 200 };
enum class Level : short { Low = -2, High = 7 };
enum class Big : long long { Far = 5000000000LL };

int pick(int seed) { return (seed * 7 + 3) % 5; }

int main() {
  Color c = Color::Red;
  if (pick(1) > 2)
    c = Color::Green;
  Level l = Level::Low;
  if (pick(2) > 1)
    l = Level::High;
  Big b = Big::Far;
  auto odd = static_cast<Color>(pick(3) + 250);
  std::println("{} {} {} {}", std::to_underlying(c), std::to_underlying(l),
               std::to_underlying(b), std::to_underlying(odd));
  int sum = std::to_underlying(l) * 10 + std::to_underlying(c);
  std::println("{} {}", sum, std::to_underlying(b) / 1000LL);
  return 0;
}
