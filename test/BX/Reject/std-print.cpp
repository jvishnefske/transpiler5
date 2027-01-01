// FR-292: the std::format fields the Kernel cannot carry exactly are named
// in std::format terms, located, and never silently emitted. Each refusal
// below is a field whose printf twin is NOT byte-identical (`{}` on a double
// is the shortest round-trip form, not %f; `{:x}` on a signed value prints
// sign and magnitude; a centred or filled field has no printf spelling), or
// a form the Kernel has no node for (a reordering arg-id, a width on a
// string). Parsed under -std=c++23.
// RUN: not %emitrust-bx %s 2>&1 | FileCheck %s
#include <cstdio>
#include <print>

int main() {
    int n = 3;
    double x = 1.5;
    // CHECK: std-print.cpp:[[@LINE+1]]:24: error: unsupported: std::format field '{0}' of type 'double'
    std::println("{}", x);
    // CHECK: std-print.cpp:[[@LINE+1]]:26: error: unsupported: std::format integer field '{0:x}'
    std::println("{:x}", n);
    // CHECK: std-print.cpp:[[@LINE+1]]:27: error: unsupported: std::format fill or centre alignment in '{0: ^5}'
    std::println("{:^5}", n);
    // CHECK: std-print.cpp:[[@LINE+1]]:5: error: unsupported: std::format string that reorders, repeats or skips its arguments
    std::println("{1} {0}", n, n);
    // CHECK: std-print.cpp:[[@LINE+1]]:26: error: unsupported: std::format string field '{0:6}'
    std::println("{:6}", "ab");
    // CHECK: std-print.cpp:[[@LINE+1]]:29: error: unsupported: std::format floating field '{0:+.2f}'
    std::println("{:+.2f}", x);
    // CHECK: std-print.cpp:[[@LINE+1]]:5: error: unsupported: std::println to a FILE* stream other than stderr
    std::println(stdout, "{}", n);
    return 0;
}
