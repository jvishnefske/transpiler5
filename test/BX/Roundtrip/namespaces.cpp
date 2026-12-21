// FR-260: C++ namespaces <=> Rust modules under --check-roundtrip (laws 1
// and 2 on both sides through real clang). Pins the canonical: one `mod`
// per namespace (the reopened `geo` and the C++17 `geo::inner` merge into
// the first block -- normal form N13), `pub mod` when nested, `pub fn` in a
// module and plain `fn` for an anonymous-namespace member; a call is bare
// only to the SAME namespace (`scale` inside geo::inner is the INNER one:
// inner hides outer on both sides) and absolute otherwise (`::geo::scale`
// <=> `crate::geo::scale`, `::scale` <=> `crate::scale`), so no reference
// depends on declaration order. The out-of-line `int geo::inner::depth()`,
// the using-directive and the namespace alias are spelling only (clang
// resolves every reference); sibling namespaces both define `scale`. C++
// prototypes are re-derived inside their namespace.
// RUN: %emitrust-bx --check-roundtrip %s | FileCheck %S/Inputs/namespaces.cpp.checks
// RUN: %emitrust-bx --emit=cpp %s | FileCheck --check-prefix=CPP %S/Inputs/namespaces.cpp.checks
#include <cstdio>

int scale(int x) {
    return x * 2;
}

namespace geo {

int scale(int x);

namespace {

int clampi(int x, int hi) {
    if (x > hi) {
        return hi;
    }
    return x;
}

}  // namespace

int area(int w, int h) {
    return clampi(scale(w) * h, 1000);
}

}  // namespace geo

namespace geo::inner {

int scale(int x) {
    return x * 4;
}

int depth();

int twice(int x) {
    return scale(x) + geo::scale(x) + ::scale(x);
}

}  // namespace geo::inner

namespace color {

int scale(int x) {
    return x + 7;
}

}  // namespace color

namespace geo {

int scale(int x) {
    return x * 3;
}

}  // namespace geo

int geo::inner::depth() {
    return 2;
}

using namespace color;
namespace gi = geo::inner;

int main() {
    std::printf("%d %d %d\n", geo::area(3, 5), gi::twice(6), color::scale(8));
    std::printf("%d %d\n", ::scale(9), geo::inner::depth());
    return 0;
}


