// REQUIRES: cargo
// FR-292: emitrust-bx C++23 -> Rust, std::print / std::println import into
// the same Kernel Print as printf (byte-diff vs clang++ -std=c++23). Pins
// each field the Kernel can carry exactly: `{}` / `{:d}` on every integer
// width (the Kernel derives the conversion from the type), a width with the
// default right alignment, `<`, and `0`; `{:.Nf}` / `{:f}` on double
// (bx::fmt_f, so NaN prints as glibc and std::format do); plain char as a
// CHARACTER and `{:d}` as its UNSIGNED CHAR value (P2909); a string literal, a std::string and a
// c_str() as text; `{{`/`}}` and `%` in the text; println's newline; and
// std::println(stderr, ..) onto eprint!. Inputs come from an LCG seeded per
// call, so nothing is a compile-time constant. UB-free.
// RUN: %emitrust-bx --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out 2> %t.native.err
// RUN: %t.crate/target/release/bx_cpp23_std_print > %t.rust.out 2> %t.rust.err
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %t.native.err %t.rust.err
#include <cstdio>
#include <print>
#include <string>

int lcg(int seed, int range) {
    auto x = static_cast<unsigned>(seed) * 1103515245U + 12345U;
    return static_cast<int>((x >> 16) % static_cast<unsigned>(range)) - range / 2;
}

int main() {
    int a = lcg(1, 2000);
    auto b = static_cast<long long>(lcg(2, 100000)) * 1000000LL;
    auto u = static_cast<unsigned>(lcg(3, 1000) + 500);
    auto w = static_cast<unsigned long long>(u) * 4000000000ULL;
    auto z = static_cast<std::size_t>(lcg(4, 100) + 50);
    auto sh = static_cast<short>(lcg(5, 600));
    double d = lcg(6, 10000) / 7.0;
    auto c = static_cast<char>('a' + lcg(7, 20) + 10);
    std::string s = "text";
    std::println("int {} {:d} [{:6}] [{:<6}] [{:06}] [{:>6}]", a, a, a, a, a, a);
    std::println("wide {} {} {} {} {}", b, u, w, z, sh);
    std::println("double {:.2f} {:f} {:.0f} {:.10f}", d, d, d, d);
    std::println("char {} {:c} {:d}", c, c, c);
    auto neg = static_cast<char>(-1 - lcg(90, 100));
    std::println("negchar {:d} {}", neg, static_cast<int>(neg));
    std::println("str {} {} {} {{literal}} 100%", "lit", s, s.c_str());
    std::print("no newline {}", a);
    std::print("\n");
    std::println(stderr, "stderr {} {}", a, "done");
    return 0;
}
