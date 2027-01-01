// FR-250: the out-of-subset C++ constructs are named IN C++ TERMS, located,
// and never silently emitted: each of these must be a Residual (a wrong
// lowering of any would be a silent miscompile, e.g. `x = y = 3` or a
// non-canonical `for` whose bound C++ re-evaluates every iteration). A
// std::print argument residual is located at the offending ARGUMENT.
// RUN: not %emitrust-bx %s 2>&1 | FileCheck %s
#include <print>
#include <cstdio>

double half(double x) { return x / 2.0; }

void g(int n, unsigned long long w, std::size_t z) {
    int x = 0;
    std::println("{} {}", w, z);
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:9: error: unsupported: assignment used as a value
    x = n = 3;
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: do-while loop
    do { x = x + 1; } while (x < n);
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: variable of type 'float'
    float f = 1.5f;
    x = x + static_cast<int>(f);
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: declaration without an initializer
    int u;
    u = 2;
    x = x + u;
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: list-initialization (the subset spells it `T x = e;`)
    int v{4};
    x = x + v;
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:24: error: unsupported: std::format string field of something other than a string literal or std::string
    std::println("{}", n > 0 ? "a" : "b");
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:26: error: unsupported: std::format integer field '{0:+}'
    std::println("{:+}", n);
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:29: error: unsupported: std::format floating field '{0:8.2f}'
    std::println("{:8.2f}", half(3.0));
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:20: error: unsupported: call to library function 'puts'
    const int pr = puts("x");
    x = x + pr;
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: counting loop body assigns the loop variable 'i'
    for (int i = 0; i < 3; ++i) { i = 5; }
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)`
    for (int i = 0; i < n; i = i + 1) {
        x = x + i;
    }
    // CHECK: cxx-constructs.cpp:[[@LINE+1]]:5: error: unsupported: identifier 'match' is a Rust keyword
    int match = 1;
    std::println("{}", x + match);
}

int main() {
    g(1, 2ULL, 3);
    return 0;
}
