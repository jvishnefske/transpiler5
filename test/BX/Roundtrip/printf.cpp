// FR-250, FR-292: the std::print / std::println <=> print! rows under
// --check-roundtrip. Pins the probed mapping: integer width/flags map to
// {:W} {:<W} {:0W}; every {:f}/{:.Nf} goes through the bx::fmt_f helper
// (libstdc++ and glibc spell NaN "nan"/"-nan", Rust "NaN"); a char through
// bx::chr; a string only with a literal; { } escaped as {{ }}; `{:d}`,
// `{:>W}`, `{:.6f}` and `{:c}` import as `{}`, `{:W}`, `{:f}` and `{}` and
// print back canonically (the printf spellings of the same rows are the
// same Kernel: tools/emitrust-bx/tests/test_cxx_import.py).
// RUN: %emitrust-bx --check-roundtrip %s | FileCheck %S/Inputs/printf.cpp.checks
// RUN: %emitrust-bx --emit=cpp %s | FileCheck --check-prefix=CPP %S/Inputs/printf.cpp.checks
#include <print>

int main() {
    int i = -42;
    long long l = 1234567890123LL;
    unsigned u = 7u;
    unsigned long long ul = 18446744073709551615ULL;
    std::size_t z = 99;
    double d = 2.5;
    char c = 'q';
    std::println("{}|{:>5}|{:<5}|{:05}|{:d}", i, i, i, i, i);
    std::println("{} {:d} {} {} {} {:d}", l, l, u, ul, z, z);
    std::println("{:f} {:.0f} {:.2f} {:.6f}", d, d, d, d);
    std::println("{:c} {} {{braces}} 100%", c, "str");
    return 0;
}


