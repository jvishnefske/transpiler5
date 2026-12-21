// FR-277: namespace-scope scalar constants, C++ -> canonical C++ and Rust
// under --check-roundtrip (laws 1-2 on both sides through real clang).
// Pinned: `static const`, `constexpr`, `inline constexpr` and plain `const`
// are ONE normal form, printed `const T k = e;` <=> `const k: T = e;` (at
// namespace scope a const object already has internal linkage, and the
// subset has no context `constexpr` adds); the constants block sits after
// the structs and before every function, in C++ definition order; a constant
// in a named namespace is `pub const` in its `mod`, one in an anonymous
// namespace a private `const`; a reference is bare in its own namespace and
// absolute otherwise (`::kA` <=> `crate::kA`); unsigned arithmetic keeps the
// wrapping_* methods (const fn) and a narrowing initializer keeps its
// conversion (`300i32 as u8`); a const counting-loop bound; a lambda using a
// constant captures NOTHING (`[]` -- C++ cannot capture a non-automatic);
// the crate opts out of the upper-case lint once, first. The printed C++ is
// a fixed point and the printed Rust prints the same C++.
// RUN: %emitrust-bx --check-roundtrip --emit=rust %s | FileCheck %S/Inputs/consts.cpp.checks
// RUN: %emitrust-bx --emit=cpp %s -o %t.cpp
// RUN: FileCheck --check-prefix=CPP --input-file=%t.cpp %S/Inputs/consts.cpp.checks
// RUN: not grep -E "static const|constexpr" %t.cpp
// RUN: %emitrust-bx --emit=cpp %t.cpp | diff %t.cpp -
// RUN: %emitrust-bx --emit=rust %s -o %t.rs
// RUN: %emitrust-bx --emit=cpp %t.rs | diff %t.cpp -
#include <cstdint>
#include <cstdio>

static const int kA = 7;
constexpr int kB = kA * 3;
inline constexpr int kC = 2;
const std::uint32_t kWrap = 0xFFFFFFFFu + 2u;
const std::uint32_t kNeg = 0u - 5u;
const std::uint8_t kNarrow = 300;
static const double kScale = 1.414213562;
static const int kFixed = static_cast<int>(kScale * (1 << 13));
const std::size_t kLen = std::size_t(1) << (std::size_t(15) - std::size_t(9));
const bool kBig = kB > 20;

namespace codec {
const int kShift = kC + 1;
namespace {
const int kMask = (1 << kShift) - 1;
}
int Pack(int v) {
    return (v & kMask) | ::kA;
}
}  // namespace codec

int main() {
    int s = 0;
    for (int i = 0; i < kB; ++i) {
        s += codec::Pack(i);
    }
    auto add = [](int x) { return x + kA; };
    std::printf("%d %d %u %u %d\n", s, add(kC), kWrap, kNeg, (int)kNarrow);
    std::printf("%d %zu %d %.3f %d\n", kFixed, kLen, (int)kBig, kScale, codec::kShift);
    return 0;
}


