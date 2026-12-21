// FR-285 R5: typedef elimination under --normalize, C++ -> canonical subset
// C++ and Rust. A scalar `typedef T N;` / `using N = T;` at translation-unit
// scope is a NAME for a type, so every written spelling of N becomes T and the
// declaration is dropped (zlib's `uLong`, `Bytef`, `uInt` are exactly this).
// Pinned: the canonical outputs of both languages, the located `note:
// normalized: typedef` per eliminated typedef (chained ones resolve through
// the earlier one: Bytef -> Byte -> unsigned char), laws 1-2 on the OUTPUT
// (--check-roundtrip re-imports the printed C++ WITHOUT --normalize), the
// cpp -> cpp fixed point, and the OFF run: without --normalize every typedef
// keeps the pre-FR-285 refusal byte-for-byte. `adler` is also the unsigned
// counter loop R1 rewrites, so the two rules compose.
// RUN: %emitrust-bx --normalize --check-roundtrip %s 2> %t.notes | FileCheck %s
// RUN: FileCheck --check-prefix=NOTE --input-file=%t.notes %s
// RUN: %emitrust-bx --normalize --emit=cpp %s -o %t.cpp 2> /dev/null
// RUN: FileCheck --check-prefix=CPP --input-file=%t.cpp %s
// RUN: %emitrust-bx --emit=cpp %t.cpp | diff %t.cpp -
// RUN: not %emitrust-bx %s 2>&1 | FileCheck --check-prefix=OFF %s
// NOTE: normalize-typedef.cpp:29:1: note: normalized: typedef 'uLong' -> 'unsigned long'
// NOTE-NEXT: normalize-typedef.cpp:30:1: note: normalized: typedef 'Byte' -> 'unsigned char'
// NOTE-NEXT: normalize-typedef.cpp:31:1: note: normalized: typedef 'Bytef' -> 'unsigned char'
// NOTE-NEXT: normalize-typedef.cpp:32:1: note: normalized: typedef 'uInt' -> 'unsigned int'
// NOTE-NEXT: normalize-typedef.cpp:33:1: note: normalized: typedef 'Int32' -> 'int'
// NOTE-NEXT: normalize-typedef.cpp:38:5: note: normalized: for->while
// OFF: normalize-typedef.cpp:29:1: error: unsupported: type alias
// OFF: normalize-typedef.cpp:33:1: error: unsupported: type alias
#include <cstdio>
#include <vector>

using uLong = unsigned long;
using Byte = unsigned char;
using Bytef = Byte;
using uInt = unsigned int;
using Int32 = int;

uLong adler(uLong adler0, const Bytef* buf, uInt len) {
    uLong a = adler0 & 0xffff;
    uLong b = (adler0 >> 16) & 0xffff;
    for (uInt i = 0; i < len; ++i) {
        a = (a + buf[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

Int32 mix(Int32 x, Byte y) {
    return static_cast<Int32>(static_cast<uInt>(x) * 31u + y);
}

int main() {
    std::vector<Bytef> data = {104, 101, 108, 108, 111};
    std::printf("%lu\n", adler(1, data.data(), 5));
    std::printf("%d\n", mix(-7, 200));
    return 0;
}

// CHECK: fn adler(mut adler0: usize, mut buf: &[u8], mut len: u32) -> usize {
// CHECK-NEXT:     let mut a: usize = adler0 & 65535usize;
// CHECK-NEXT:     let mut b: usize = (adler0 >> 16) & 65535usize;
// CHECK-NEXT:     {
// CHECK-NEXT:         let mut i: u32 = 0u32;
// CHECK-NEXT:         while i < len {
// CHECK-NEXT:             a = a.wrapping_add(buf[i as usize] as usize) % 65521usize;
// CHECK-NEXT:             b = b.wrapping_add(a) % 65521usize;
// CHECK-NEXT:             i = i.wrapping_add(1u32);
// CHECK-NEXT:         }
// CHECK-NEXT:     }
// CHECK-NEXT:     return (b << 16) | a;
// CHECK-NEXT: }
// CHECK-EMPTY:
// CHECK-NEXT: fn mix(mut x: i32, mut y: u8) -> i32 {
// CHECK-NEXT:     return (x as u32).wrapping_mul(31u32).wrapping_add(y as u32) as i32;
// CHECK-NEXT: }
// CHECK-EMPTY:
// CHECK-NEXT: fn main() {
// CHECK-NEXT:     let mut data: Vec<u8> = vec![104u8, 101u8, 108u8, 108u8, 111u8];
// CHECK-NEXT:     print!("{}\n", adler(1usize, &data[..], 5u32));
// CHECK-NEXT:     print!("{}\n", mix(-7, 200u8));
// CHECK-NEXT: }
//
// CPP: #include <cstdio>
// CPP-NEXT: #include <vector>
// CPP-EMPTY:
// CPP-NEXT: std::size_t adler(std::size_t adler0, const unsigned char* buf, unsigned len) {
// CPP-NEXT:     std::size_t a = adler0 & static_cast<std::size_t>(65535);
// CPP-NEXT:     std::size_t b = (adler0 >> 16) & static_cast<std::size_t>(65535);
// CPP-NEXT:     {
// CPP-NEXT:         unsigned i = 0U;
// CPP-NEXT:         while (i < len) {
// CPP-NEXT:             a = (a + static_cast<std::size_t>(buf[static_cast<std::size_t>(i)])) % static_cast<std::size_t>(65521);
// CPP-NEXT:             b = (b + a) % static_cast<std::size_t>(65521);
// CPP-NEXT:             ++i;
// CPP-NEXT:         }
// CPP-NEXT:     }
// CPP-NEXT:     return (b << 16) | a;
// CPP-NEXT: }
// CPP-EMPTY:
// CPP-NEXT: int mix(int x, unsigned char y) {
// CPP-NEXT:     return static_cast<int>((static_cast<unsigned>(x) * 31U) + static_cast<unsigned>(y));
// CPP-NEXT: }
// CPP-EMPTY:
// CPP-NEXT: int main() {
// CPP-NEXT:     std::vector<unsigned char> data = {static_cast<unsigned char>(104), static_cast<unsigned char>(101), static_cast<unsigned char>(108), static_cast<unsigned char>(108), static_cast<unsigned char>(111)};
// CPP-NEXT:     std::printf("%zu\n", adler(static_cast<std::size_t>(1), data.data(), 5U));
// CPP-NEXT:     std::printf("%d\n", mix(-7, static_cast<unsigned char>(200)));
// CPP-NEXT:     return 0;
// CPP-NEXT: }
