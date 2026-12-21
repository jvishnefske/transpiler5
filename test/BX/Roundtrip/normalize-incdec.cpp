// FR-254 R3 under --normalize, C++ -> canonical subset C++ and Rust. A
// POSTFIX increment/decrement used as a value that the subset refuses (on
// `*p` or a pointer local; a local integer `i++` is already a Kernel IncDec)
// is rewritten to "read the old value in place, then a separate `++x;`", and
// `return E;` to `const T bx_ret = E; ++x; return bx_ret;`. Pinned: the
// four measured woff2/brunsli shapes (an index through `(*offset)++` in a
// range-for, a call on the right-hand side, a pointer post-increment store,
// a `return` of a post-increment read), a declaration with a post-DECREMENT
// inside an R1-rewritten stride loop (rules compose), the fresh temporary
// skipping a name the translation unit declares (`bx_ret` -> `bx_ret1`), the
// located `note: normalized:` per applied rule, laws 1-2 on the OUTPUT
// (--check-roundtrip re-imports the printed C++ WITHOUT --normalize), the
// cpp -> cpp fixed point, and the OFF run: without --normalize every site
// keeps its pre-R3 refusal at the `++`.
// RUN: %emitrust-bx --normalize --check-roundtrip %s 2> %t.notes | FileCheck %S/Inputs/normalize-incdec.cpp.checks
// RUN: FileCheck --check-prefix=NOTE --input-file=%t.notes %S/Inputs/normalize-incdec.cpp.checks
// RUN: %emitrust-bx --normalize --emit=cpp %s -o %t.cpp 2> /dev/null
// RUN: FileCheck --check-prefix=CPP --input-file=%t.cpp %S/Inputs/normalize-incdec.cpp.checks
// RUN: %emitrust-bx --emit=cpp %t.cpp | diff %t.cpp -
// RUN: not %emitrust-bx %s 2>&1 | FileCheck --check-prefix=OFF %S/Inputs/normalize-incdec.cpp.checks
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

int ValueMarker(int tag) {
    return tag * 8 + 2;
}

void Pack(std::uint8_t* dst, std::size_t* offset, const std::vector<int>& v) {
    for (int x : v) {
        const auto packed_byte = static_cast<std::uint8_t>(x & 0xff);
        dst[(*offset)++] = packed_byte;
    }
}

void Marks(int* data, std::size_t* pos, int tag) {
    data[(*pos)++] = ValueMarker(tag);
}

void StoreBase128(std::uint8_t* data, int val, int len) {
    for (int i = 0; i < len; ++i) {
        *(data++) = (val & 0x7f) | (i + 1 < len ? 0x80 : 0);
        val >>= 7;
    }
}

int ReadByte(const std::uint8_t* data, std::size_t* pos) {
    return data[(*pos)++];
}

int Strided(const int* d, std::size_t* pos, int n) {
    int bx_ret = 0;
    for (int i = 0; i < n; i += 3) {
        const int b = d[(*pos)--];
        bx_ret += b * i;
    }
    return bx_ret + d[(*pos)++];
}

int main() {
    std::vector<std::uint8_t> buf(8, 0);
    std::vector v = {300, 7, 41};
    std::size_t off = 1;
    Pack(buf.data(), &off, v);
    StoreBase128(buf.data() + 4, 1000, 2);
    std::vector ints(8, 5);
    std::size_t pos = 2;
    Marks(ints.data(), &pos, 3);
    std::size_t at = 3;
    const int b = ReadByte(buf.data(), &at);
    std::size_t back = 6;
    const int s = Strided(ints.data(), &back, 7);
    std::printf("%d %d %d %d %d %d %d\n", static_cast<int>(off), buf[2], buf[5], ints[2], b, s,
                static_cast<int>(back));
    return 0;
}




