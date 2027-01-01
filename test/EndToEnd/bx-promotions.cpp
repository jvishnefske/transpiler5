// REQUIRES: cargo
// FR-250: emitrust-bx C++ -> Rust, the usual-arithmetic-conversion traps,
// end to end (byte-diff vs clang++). Every one of these is an IMPLICIT C++
// conversion the Kernel must make explicit with the exact C++ semantics:
// a signed/unsigned comparison converts the int to unsigned (1 <
// 4000000000u is true, where a comparison done as signed would say false;
// the int operands are never negative, so no comparison has a surprising
// C++ answer, yet a lost conversion still changes the output), unsigned char + unsigned char promotes to int (no u8 wrap),
// int + unsigned long long converts to unsigned long long, a compound
// assignment computed in a WIDER type narrows back (`c += 100` on a char,
// `i *= 2.5` on an int), ++ on a char wraps through int, and bool <-> int
// both ways. Distinct values at every call site.
// RUN: %emitrust-bx --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/bx_promotions > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
#include <cstdio>
#include <print>

bool lt_mixed(int a, unsigned b) {
    return a < b;
}

int add_uc(unsigned char a, unsigned char b) {
    return a + b;
}

unsigned long long mix_wide(int a, unsigned long long b) {
    return a + b;
}

int char_compound(char c, int k) {
    c += k;
    char d = c;
    ++d;
    d++;
    return d;
}

int int_times_double(int i, double f) {
    i *= f;
    i -= 0.75;
    return i;
}

int bools(bool p, int q) {
    const int pi = p;
    int r = pi + pi;
    bool s = q;
    bool t = !q;
    const int si = s;
    const int ti = t;
    return r * 100 + si * 10 + ti;
}

int main() {
    std::println("lt {} {} {}", static_cast<int>(lt_mixed(1, 4000000000u)), static_cast<int>(lt_mixed(3, 4u)), static_cast<int>(lt_mixed(7, 2u)));
    std::println("uc {} {}", add_uc(200, 100), add_uc(1, 2));
    std::println("wide {} {}", mix_wide(-5, 3ULL), mix_wide(9, 18446744073709551000ULL));
    std::println("cc {} {} {}", char_compound('a', 100), char_compound(-100, -40), char_compound(120, 5));
    std::println("id {} {}", int_times_double(7, 2.5), int_times_double(-3, 1.1));
    std::println("bools {} {} {}", bools(true, 0), bools(false, 42), bools(true, -1));
    unsigned char uc = 255;
    ++uc;
    unsigned short_wrap = 65535u;
    short_wrap += 1u;
    std::println("tail {} {} {}", uc, short_wrap, static_cast<int>(1 < 3000000000u));
    return 0;
}
