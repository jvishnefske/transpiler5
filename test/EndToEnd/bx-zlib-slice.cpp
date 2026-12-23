// REQUIRES: cargo
// FR-285: THREE FUNCTIONS OF ZLIB 1.3.2, VERBATIM, through emitrust-bx
// --normalize to a Rust crate, byte-diffed against clang++ of the same source.
// compressBound_z and compressBound are compress.c's, bi_reverse is trees.c's
// (the zlib license, https://zlib.net/zlib_license.html, permits this copy;
// Copyright (C) 1995-2026 Jean-loup Gailly and Mark Adler). Only the lines
// above the functions are written here: `ZEXPORT` and `local` are the macros
// zconf.h and zutil.h define, and the typedefs are zconf.h's, in zlib's own
// spelling -- so what is under test is the REAL code shape: a typedef name
// (`uLong`, `z_size_t`) in every parameter, return and local (R5), a `static`
// internal function (N21), a do-while whose body is `code >>= 1, res <<= 1;`
// (R2 and R6), an unsigned wrap-around the Rust must spell `.wrapping_add`.
// This is the stage the census cannot see: emit, `cargo build`, run, byte-diff,
// zero `unsafe`; the other clean functions the census counts (19 in all on the
// zlib / bzip2 corpus) are NOT validated here (see FR-285).
// RUN: %emitrust-bx --normalize --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/bx_zlib_slice > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: not grep -q unsafe %t.crate/src/main.rs
#include <cstddef>
#include <cstdio>
#include <print>

#define ZEXPORT
#define local static
using Byte = unsigned char;
using uInt = unsigned int;
using uLong = unsigned long;
using z_size_t = size_t;

z_size_t ZEXPORT compressBound_z(z_size_t sourceLen) {
    z_size_t bound = sourceLen + (sourceLen >> 12) + (sourceLen >> 14) +
                     (sourceLen >> 25) + 13;
    return bound < sourceLen ? (z_size_t)-1 : bound;
}

uLong ZEXPORT compressBound(uLong sourceLen) {
    z_size_t bound = compressBound_z(sourceLen);
    return (uLong)bound != bound ? (uLong)-1 : (uLong)bound;
}

local unsigned bi_reverse(unsigned code, int len) {
    unsigned res = 0;
    do {
        res |= code & 1;
        code >>= 1, res <<= 1;
    } while (--len > 0);
    return res >> 1;
}

int main() {
    std::println("{} {} {} {}", compressBound(0), compressBound(1000), compressBound(123456789), compressBound(0xffffffffffffffffUL));
    std::println("{} {} {} {}", bi_reverse(13u, 4), bi_reverse(1u, 1), bi_reverse(4095u, 12), bi_reverse(0xabcdu, 15));
    return 0;
}
