// REQUIRES: cargo
// FR-285 R5: emitrust-bx --normalize eliminates scalar typedefs, C++ -> Rust,
// byte-diffed against clang++ of the ORIGINAL (typedef) source -- the rewrite
// must not change behaviour. The program is zlib's shape: `uLong`, `uInt`,
// `Byte` / `Bytef` (a chained typedef) and an `Int32` alias, used as
// parameters, returns, locals, casts and a vector element; an Adler-32 and a
// CRC-style table-less checksum over a generated buffer, a signed/unsigned mix
// whose result changes if a typedef resolves to the wrong width, and a
// narrowing through `Byte`. UB-free (unsigned arithmetic, narrowing by cast),
// inputs from an LCG.
// RUN: %emitrust-bx --normalize --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/bx_normalize_typedef > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: not grep -q unsafe %t.crate/src/main.rs
#include <cstdio>
#include <vector>
#include <print>

typedef unsigned long uLong;
typedef unsigned int uInt;
typedef unsigned char Byte;
typedef Byte Bytef;
using Int32 = int;
using Int16 = short;

uInt next(uInt x) {
    return x * 1103515245U + 12345U;
}

uLong adler(uLong adler0, const Bytef* buf, uInt len) {
    uLong a = adler0 & 0xffff;
    uLong b = (adler0 >> 16) & 0xffff;
    for (uInt i = 0; i < len; ++i) {
        a = (a + buf[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

uInt crc_like(uInt crc, const Bytef* buf, uInt len) {
    uInt c = ~crc;
    for (uInt i = 0; i < len; ++i) {
        c ^= buf[i];
        for (Int32 k = 0; k < 8; ++k) {
            c = (c & 1U) != 0U ? (c >> 1) ^ 0xedb88320U : c >> 1;
        }
    }
    return ~c;
}

Int32 mix(Int32 x, Byte y, Int16 z) {
    return static_cast<Int32>(static_cast<uInt>(x) * 31U + y + static_cast<uInt>(static_cast<Int32>(z)));
}

Byte narrow(uLong v) {
    return static_cast<Byte>(v);
}

int main() {
    std::vector<Bytef> data;
    uInt seed = 42;
    for (uInt i = 0; i < 300; ++i) {
        seed = next(seed);
        data.push_back(static_cast<Bytef>(seed >> 24));
    }
    std::println("adler {}", adler(1, data.data(), 300));
    std::println("adler-part {}", adler(7, data.data(), 17));
    std::println("crc {}", crc_like(0, data.data(), 300));
    std::println("mix {} {}", mix(-7, 200, -3), mix(100000, 255, 32000));
    std::println("narrow {} {}", static_cast<Int32>(narrow(300)), static_cast<Int32>(narrow(65535)));
    return 0;
}
