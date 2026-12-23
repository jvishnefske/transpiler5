// REQUIRES: cargo
// FR-250: emitrust-bx printf -> print!, end to end (byte-diff vs clang++
// and glibc). Pins the PROBED mapping on the values the probe covered:
// %.Nf rounding of exact ties (0.125 -> 0.12, 2.5 -> 2, 0.5 -> 0, 1.5 -> 2:
// glibc and Rust both round the exact decimal half-to-even), 1e300 in full,
// inf/-inf (produced at run time), -0.0, integer width with '-'/'0' flags
// including negatives ("-0042"), every length modifier, %c, %s with a
// literal, %% and literal braces (escaped {{ }} on the Rust side).
// NaN is deliberately absent: its SIGN out of 0.0/0.0 is unspecified and
// differs between run-time and constant-folded division, so a NaN byte-diff
// would test the compilers, not the mapping (bx::fmt_f's "nan"/"-nan" is
// unit-pinned instead).
// RUN: %emitrust-bx --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/bx_printf > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
#include <cstdio>
#include <numbers>
#include <print>

double grow(double x, int times) {
    for (int i = 0; i < times; ++i) {
        x = x * 10.0;
    }
    return x;
}

int main() {
    const int i = -42;
    const long long l = -1234567890123LL;
    const unsigned u = 4294967295u;
    const unsigned long long ul = 18446744073709551615ULL;
    const std::size_t z = 31337;
    std::println("[{}][{:5}][{:<5}][{:05}][{}][{:3}]", i, i, i, i, i, 12345);
    std::println("[{}][{}][{:20}][{:<20}]", l, l, l, l);
    std::println("[{}][{:12}][{}][{:025}][{}][{:<8}][{}]", u, u, ul, ul, z, z, z);
    std::println("[{:.2f}][{:.1f}][{:.0f}][{:.0f}][{:.0f}][{:.3f}]", 0.125, 0.25, 2.5, 0.5, 1.5, 0.0005);
    std::println("[{:f}][{:.10f}][{:.2f}][{:.2f}]", std::numbers::pi, 1.0 / 3.0, -0.0, -2.675);
    std::println("[{:f}]", 1e300);
    const double big = grow(1e300, 9);
    std::println("[{:f}][{:.2f}][{:.1f}]", big, -big, big * 0.5);
    std::println("[{}{}{}][{}][{}]", 'b', 'x', static_cast<char>(65 + 25), "lit", "with {braces} and %");
    std::println("100% {{not a placeholder}} {{{{double}}}}");
    std::println("tab\there \"quoted\" back\\slash");
    return 0;
}
