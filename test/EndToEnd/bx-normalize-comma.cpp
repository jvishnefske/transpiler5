// REQUIRES: cargo
// FR-285 R6: emitrust-bx --normalize splits a comma expression in statement
// position into statements, C++ -> Rust, byte-diffed against clang++ of the
// ORIGINAL source. The rows: a comma chain (`x += 1, y = x * 2, z = y + x;`
// must run left to right and see each earlier effect), the step of a `for`
// (`i += 3, j--`: R1 and R6 together), zlib's `bi_reverse` shape (a do-while
// whose body is `code >>= 1, res <<= 1;`: R2 and R6), an unbraced if/else with
// comma bodies, and a comma step whose second operand reads the counter the
// first one just changed. UB-free (unsigned arithmetic, bounded counters).
// RUN: %emitrust-bx --normalize --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/bx_normalize_comma > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: not grep -q unsafe %t.crate/src/main.rs
#include <cstdio>
#include <print>

unsigned chain(unsigned a) {
    unsigned x = a;
    unsigned y = 0;
    unsigned z = 0;
    x += 1, y = x * 2, z = y + x;
    return x + y + z;
}

unsigned two_vars(unsigned n) {
    unsigned s = 0;
    for (unsigned i = 0, j = n; i < j; i += 3, j--) {
        s = (s * 31u + i * j) % 10007u;
    }
    return s;
}

unsigned bi_reverse(unsigned code, int len) {
    unsigned res = 0;
    do {
        res |= code & 1u;
        code >>= 1, res <<= 1;
    } while (--len > 0);
    return res >> 1;
}

unsigned branches(unsigned n) {
    unsigned x = n;
    unsigned y = 0;
    if (n % 2u == 0u)
        x += 5u, y += x;
    else
        x ^= 9u, y ^= x;
    return x * 3u + y;
}

unsigned reads_the_counter(unsigned n) {
    unsigned s = 1;
    for (unsigned i = 1; i < 30u; i += 3u, s += i) {
        s = (s * 7u + i + n) % 10007u;
    }
    return s;
}

int main() {
    std::println("{} {} {}", chain(3), chain(40), chain(0));
    std::println("{} {} {}", two_vars(20), two_vars(31), two_vars(2));
    std::println("{} {} {}", bi_reverse(13u, 4), bi_reverse(1u, 1), bi_reverse(4095u, 12));
    std::println("{} {}", branches(6), branches(7));
    std::println("{} {}", reads_the_counter(5), reads_the_counter(900));
    return 0;
}
