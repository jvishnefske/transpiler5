// RUN: emitrust-import-c %S/Inputs/memset-typed-splat/local.c | FileCheck %S/Inputs/memset-typed-splat.c.checks --check-prefix=LOCAL
// RUN: emitrust-import-c %S/Inputs/memset-typed-splat/member.c | FileCheck %S/Inputs/memset-typed-splat.c.checks --check-prefix=MEMBER
// RUN: emitrust-import-c %S/Inputs/memset-typed-splat/indexing.c | FileCheck %S/Inputs/memset-typed-splat.c.checks --check-prefix=INDEX

// FR-97: byte-splat memset over TYPED integer arrays — the
// generalization of FR-87's gated u32 member subset to every mapped
// width (i16/u16/i32/u32/i64/u64) and, new, to LOCAL typed arrays as
// destinations (FR-87 admitted member regions only; a local
// `int16_t last[256]` — heatshrink_encoder's do_indexing — died on the
// char-array rejection). memset semantics are bytes, so the fill is
// byte-exact exactly when the byte count provably covers whole
// elements (compile-time constant, multiple of the element size) and
// the fill byte is a compile-time constant: the fill WORD is then the
// byte replicated per width (b * 0x0101 / 0x01010101 /
// 0x0101010101010101, endianness-neutral because all bytes are equal).
// Pinned: the REPLICATION CONSTANTS for the non-symmetric byte 0xAB
// (0xABAB = -21589i16 / 43947u16, 0xABABABAB = -1414812757i32,
// 0xABAB..AB = -6076574518398440533i64) and for 0xFF (-1i16, u64's
// exact all-ones 18446744073709551615) — a hand-picked word constant
// is exactly the miscompile FR-87's byte-diff caught; the sizeof(a)
// count spelling (a C integer constant expression, folded by
// getIntegerConstantExpr — no new folding); LOCAL i16/u16/i32/u32/
// i64/u64 destinations; MEMBER i16/u16 destinations (arrow and dot
// roots) through the FR-74/86 interception; and the per-width
// `__emitrust_memset_*` helper images, whose `n` stays the BYTE count
// while the walker strides the element size.

// Input file Inputs/memset-typed-splat/local.c.

// Every requested per-width helper image is emitted exactly once, as
// safe Rust, in kStringHelpers table order; `n` stays the BYTE count.

// Input file Inputs/memset-typed-splat/member.c.

// Input file Inputs/memset-typed-splat/indexing.c.
