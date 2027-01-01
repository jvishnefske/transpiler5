// REQUIRES: cargo
// FR-292: C++23 std::print / std::println lower to Rust print!/println!
// through the printf machinery, BYTE-FOR-BYTE (diff vs clang++ -std=c++23).
// Each field below is one row of the std::format -> printf mapping in
// lib/ImportC/StdFormatString.cpp: integers of every width and signedness
// (`{}` / `{:d}`, width, `<` `>`, `0` and its being ignored next to an
// alignment, `+` and ` `), the radix forms on unsigned values (`x` `X` `o`,
// `#o`), plain char as a CHARACTER (left-aligned by default) and `{:d}` as
// its UNSIGNED CHAR value (P2909: a negative char prints 128..255), float and double through `f` `e` `g` and a bare precision
// (to_chars general == %g), the `#` alternate form, infinities (computed at
// run time; NaN is left out: the SIGN of `inf - inf` differs between the
// hardware and a constant folder), C strings (left-aligned by default, precision
// truncates), `{{` `}}` and `%` in the text, manual arg-ids that reorder and
// repeat side-effect-free arguments, and println onto the stderr stream.
// Every value comes from a run-time computation, so nothing is folded.
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out 2> %t.native.err
// RUN: %t.crate/target/release/cpp23_std_print > %t.rust.out 2> %t.rust.err
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %t.native.err %t.rust.err
#include <cstdio>
#include <print>

int draw(int seed, int range) {
  auto x = static_cast<unsigned>(seed) * 1103515245U + 12345U;
  return static_cast<int>((x >> 16) & 0x7fffU) % range;
}

void integers() {
  int a = draw(1, 1000) - 500;
  int b = draw(2, 100);
  auto big = static_cast<long long>(draw(3, 30000)) * 100000000LL;
  auto u = static_cast<unsigned>(draw(4, 60000)) * 70000U;
  auto ub = static_cast<unsigned long long>(u) * 3ULL;
  auto sh = static_cast<short>(-draw(5, 3000));
  auto ush = static_cast<unsigned short>(60000 + draw(6, 5000));
  auto sc = static_cast<signed char>(-draw(7, 100));
  auto uc = static_cast<unsigned char>(200 + draw(8, 50));
  std::println("int {} {:d} [{:6}] [{:<6}] [{:>6}] [{:06}] [{:<06}]", a, b,
               a, a, b, a, b);
  std::println("sign [{:+}] [{:+}] [{: }] [{: 05}] [{:-}]", a, b, b, a, a);
  std::println("wide {} {:20} {:<20}|", big, big, -big);
  std::println("unsigned {} {:x} {:X} {:o} {:#o} {:08x} {:<8X}|", u, u, u, u,
               u, b + 0U, u);
  std::println("ull {} {:x}", ub, ub);
  std::println("small {} {} {} {} {:x}", sh, ush, sc, uc, ush);
}

void chars() {
  auto c = static_cast<char>('a' + draw(9, 26));
  auto d = static_cast<char>('A' + draw(10, 26));
  std::println("char {} {:c} {:d} [{:4}] [{:>4}] [{:<4}]", c, d, c, c, d, c);
  // P2909: `{:d}` of a negative char prints its unsigned char value
  auto neg = static_cast<char>(-1 - draw(90, 100));
  std::println("negchar {:d} {:5d} {}", neg, neg, static_cast<int>(neg));
}

void floats() {
  double x = (draw(11, 20000) - 10000) / 64.0;
  double y = draw(12, 1000) / 7.0;
  auto f = static_cast<float>(draw(13, 1000)) / 3.0F;
  double tiny = y / 1000000.0;
  double huge = y * 1e20;
  std::println("f {:f} {:.2f} {:.0f} [{:10.3f}] [{:<10.1f}] [{:+.1f}]", x, y,
               y, x, y, y);
  std::println("e {:e} {:.3e} {:E} [{:12.2e}]", x, tiny, huge, y);
  std::println("g {:g} {:g} {:g} {:.3} {:.10} {:G}", y, tiny, huge, x, y,
               huge);
  std::println("alt {:#.0f} {:#g} {:#.3g} {:#o}", y, y, x, 0U);
  std::println("zero [{:08.2f}] [{:+09.3f}] [{:<08.2f}]", x, y, x);
  std::println("float {:.3f} {:g} {:e}", f, f, f);
  double zero = draw(14, 1) * 1.0;
  double inf = 1.0 / zero;
  std::println("inf {:f} {:F} {:e} {:g} [{:8f}] [{:<8f}] [{:08f}]", inf,
               -inf, inf, -inf, inf, -inf, inf);
}

void show(const char *w) {
  std::println("str {} [{:8}] [{:>8}] [{:<8}] [{:.2}] [{:6.3}]", w, w, w, w,
               w, w);
}

void positional() {
  int a = draw(15, 100);
  int b = draw(16, 100);
  std::println("{1} {0} {1} {0:>4} {1:+}", a, b);
  std::print("no newline {} ", a);
  std::print("then {}\n", b);
  std::println("plain");
}

int main() {
  integers();
  chars();
  floats();
  show("alpha");
  show("gamma-delta");
  std::println("lit {} {{braces}} 100% {}}}{{", "x", draw(17, 50));
  positional();
  std::println(stderr, "to stderr {} {:x}", draw(18, 100), 255U);
  std::print(stderr, "{}\n", "stderr print");
  return 0;
}
