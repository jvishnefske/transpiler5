// FR-250: the printf <=> print! rows under --check-roundtrip. Pins the
// probed mapping: integer width/flags map to {:W} {:<W} {:0W}; every %f/%.Nf
// goes through the bx::fmt_f helper (glibc spells NaN "nan"/"-nan", Rust
// "NaN"); %c through bx::chr; %s only with a literal; { } escaped as {{ }};
// %i/%ld/%lu import as %d/%lld/%zu and print back canonically.
// RUN: %emitrust-bx --check-roundtrip %s | FileCheck %S/Inputs/printf.cpp.checks
// RUN: %emitrust-bx --emit=cpp %s | FileCheck --check-prefix=CPP %S/Inputs/printf.cpp.checks
#include <cstdio>

int main() {
    int i = -42;
    long long l = 1234567890123LL;
    unsigned u = 7u;
    unsigned long long ul = 18446744073709551615ULL;
    std::size_t z = 99;
    double d = 2.5;
    char c = 'q';
    printf("%d|%5d|%-5d|%05d|%i\n", i, i, i, i, i);
    printf("%lld %ld %u %llu %zu %lu\n", l, l, u, ul, z, z);
    printf("%f %.0f %.2f %.6f\n", d, d, d, d);
    printf("%c %s {braces} 100%%\n", c, "str");
    return 0;
}


