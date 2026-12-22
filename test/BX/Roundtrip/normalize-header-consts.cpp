// FR-277 + FR-254 R4 under --normalize --project-root: a main-file use of a
// constant DEFINED in a project header is no longer "global variable" -- the
// header constant is imported into ONE unity translation unit with the
// header functions, printed in the constants block. Pinned: the import is
// LAZY by reachability (`kUnused` and the array `kTable` are untouched) and
// TRANSITIVE through initializers (`kPrec` -> `kPrecBits`, dependencies
// first) and through imported header functions (`Scale` -> `kScaleBias`);
// each import is a `note: normalized: header constant` LOCATED IN THE
// HEADER; laws 1-2 hold on the output (--check-roundtrip re-imports the
// printed unity C++ without --normalize); the cpp -> cpp fixed point; and
// the OFF run keeps "global variable" for every header-constant use.
// RUN: %emitrust-bx --normalize --project-root=%S --check-roundtrip %s 2> %t.notes | FileCheck %S/Inputs/normalize-header-consts.cpp.checks
// RUN: FileCheck --check-prefix=NOTE --input-file=%t.notes %S/Inputs/normalize-header-consts.cpp.checks
// RUN: %emitrust-bx --normalize --project-root=%S --emit=cpp %s -o %t.cpp 2> /dev/null
// RUN: FileCheck --check-prefix=CPP --input-file=%t.cpp %S/Inputs/normalize-header-consts.cpp.checks
// RUN: not grep -E "kUnused|kTable" %t.cpp
// RUN: %emitrust-bx --emit=cpp %t.cpp | diff %t.cpp -
// RUN: %emitrust-bx --normalize --project-root=%S --emit=rust %s -o %t.rs 2> /dev/null
// RUN: %emitrust-bx --emit=cpp %t.rs | diff %t.cpp -
// RUN: not %emitrust-bx --normalize %s 2>&1 | FileCheck --check-prefix=OFF %S/Inputs/normalize-header-consts.cpp.checks
#include <cstdio>
#include <vector>

#include "Inputs/normalize-header-consts.h"

namespace brunsli {
static const double kSqrt2 = 1.414213562;
static const int kSqrt2FixedPoint = static_cast<int>(kSqrt2 * kPrec);
const std::size_t kMaxBypassHeaderSize = 5 * 6;

std::size_t GetBrunsliBypassSize(std::size_t jpg_size) {
    return jpg_size + kBrunsliSignatureSize + kMaxBypassHeaderSize;
}

int Mul(int q) {
    return q * kSqrt2FixedPoint + Scale(1);
}
}  // namespace brunsli

int main() {
    std::size_t bits = 0;
    while (bits < brunsli::kMaxHuffmanBits) {
        bits = bits + 4;
    }
    std::printf("%zu %zu %d\n", brunsli::GetBrunsliBypassSize(100), bits, brunsli::Mul(3));
    return 0;
}




