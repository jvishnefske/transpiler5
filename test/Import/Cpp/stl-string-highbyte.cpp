// RUN: not emitrust-import-c %S/Inputs/stl-string-highbyte/string-push.cpp 2>&1 | FileCheck %s --check-prefix=PUSHADD
// RUN: not emitrust-import-c %S/Inputs/stl-string-highbyte/string-pushback.cpp 2>&1 | FileCheck %s --check-prefix=PUSHBACK
// RUN: emitrust-import-c %S/Inputs/stl-string-highbyte/string-runtime.cpp | FileCheck %s --check-prefix=GUARD

// FR-194, the THIRD entry point of the `(x as u8) as char` defect -- and the
// one that is NOT a rendering bug and therefore does NOT get a rendering fix.
//
// `printf("%c")` and `putchar` write bytes, so they were repaired by writing
// the raw byte (test/Import/C/printf-char-raw-bytes.c); `sprintf` formats
// into a byte buffer, so it was repaired by decoding the formatted string one
// `char` per byte. `std::string` is neither. A C++ `std::string` is a byte
// sequence that may hold ANY byte; a Rust `String` is UTF-8 BY INVARIANT and
// physically cannot hold a lone byte >= 0x80. Pushing the Latin-1 `char` for
// one stores its two-byte UTF-8 encoding, so `size()` (a `len()` over that
// encoding) reports 2 where C++ reports 1 and every subsequent byte offset
// shifts -- measured on `s += (char)0xc8`, where the native binary printed 1
// and the emitted crate printed 2. There is no alternative encoding inside
// the current model, so the only sound outcomes are rejection and a loud
// failure; silence-and-wrong is the option that is not available.
//
// This file pins the split. A CONSTANT operand >= 0x80 is decidable at
// import and gets the located rejection this repo prefers. A RUNTIME operand
// is not decidable there, and refusing every runtime push would refuse the
// entire ASCII world of character-at-a-time string building for the sake of
// a value that may never occur -- so it is decided AT THE PUSH instead, by
// `__emitrust_ascii_char`, whose assert aborts the crate rather than letting
// it store two bytes for one. Lateness is acceptable; silence is not. An
// ASCII constant is decided at import and keeps its unguarded emission, so
// the common `s += '!'` spelling is byte-identical to before (stl-string.cpp).

// Input file Inputs/stl-string-highbyte/string-push.cpp.
// PUSHADD: string-push.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: std::string::operator+= of a byte >= 0x80: a Rust String is UTF-8 and cannot hold it

// Input file Inputs/stl-string-highbyte/string-pushback.cpp.
// PUSHBACK: string-pushback.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: std::string::push_back of a byte >= 0x80: a Rust String is UTF-8 and cannot hold it

// Input file Inputs/stl-string-highbyte/string-runtime.cpp.
// A RUNTIME operand cannot be decided at import, and refusing every one of
// them would refuse the whole ASCII world of character-at-a-time string
// building for the sake of a value that may never occur. It is decided at
// the push instead: `__emitrust_ascii_char` aborts the crate rather than
// letting it store two bytes for one. Lateness is acceptable here; silence
// is what is not.
// GUARD-LABEL: func.func @push_runtime
  // GUARD: %[[G0:.*]] = emitrust.call_opaque "__emitrust_ascii_char"(%{{.*}}) : (i32) -> !emitrust.opaque<"char">
  // GUARD: emitrust.method_call %{{.*}}["push"] (%[[G0]])
  // GUARD: %[[G1:.*]] = emitrust.call_opaque "__emitrust_ascii_char"(%{{.*}}) : (i32) -> !emitrust.opaque<"char">
  // GUARD: emitrust.method_call %{{.*}}["push"] (%[[G1]])
// An ASCII CONSTANT needs no guard: it is decided at import and takes the
// plain Latin-1 encoder, so the common `s += '!'` spelling is unchanged.
// GUARD-LABEL: func.func @push_ascii_constant
  // GUARD: emitrust.call_opaque "__emitrust_fmt_c"
// GUARD: emitrust.verbatim "fn __emitrust_ascii_char(x: i32) -> char {
// GUARD-SAME: assert!(b < 0x80
