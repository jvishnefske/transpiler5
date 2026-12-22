// REQUIRES: cargo
// FR-285: `std::fprintf(stderr, ..)` <=> `eprint!(..)` (diagnostic I/O, the
// error-reporting idiom of bzip2 and zlib), C++ -> Rust, byte-diffed against
// clang++ on BOTH streams separately: stdout and stderr each equal to the
// native program's. The program reports through a helper that prints a
// diagnostic and returns an error code, interleaves stdout and stderr in
// program order, and formats every conversion kind (`%d`, `%u`, `%lld`,
// `%c`, `%s` of a literal, `%.3f`, a padded `%5d`) on stderr, so a wrong
// stream or a wrong placeholder changes a compared byte. Every function that
// prints is called once per statement (FR-263: two printing calls in one
// statement are refused).
// RUN: %emitrust-bx --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out 2> %t.native.err
// RUN: %t.crate/target/release/bx_eprint > %t.rust.out 2> %t.rust.err
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %t.native.err %t.rust.err
// RUN: test -s %t.native.err
// RUN: not grep -q unsafe %t.crate/src/main.rs
#include <cstdio>
#include <print>

int report(int code, unsigned line) {
    std::println(stderr, "error {} at line {}", code, line);
    return code;
}

int step(int x) {
    if (x % 3 == 0) {
        report(x, 10U * static_cast<unsigned>(x));
        return -1;
    }
    std::println("step {}", x);
    return x * 2;
}

int main() {
    int total = 0;
    for (int i = 1; i < 8; ++i) {
        const int r = step(i);
        if (r > 0) {
            total += r;
        }
    }
    std::fprintf(stderr, "total=%d big=%lld c=%c s=%s f=%.3f w=[%5d]\n", total, 4000000000LL, 'q', "lit", 2.5, 42);
    std::println("total {}", total);
    return 0;
}
