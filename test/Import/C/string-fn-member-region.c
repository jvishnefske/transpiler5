// RUN: emitrust-import-c %S/Inputs/string-fn-member-region/local.c | FileCheck %S/Inputs/string-fn-member-region.c.checks --check-prefix=LOCAL
// RUN: emitrust-import-c %S/Inputs/string-fn-member-region/decomposed.c | FileCheck %S/Inputs/string-fn-member-region.c.checks --check-prefix=DECOMP

// FR-87: hosted byte-family <string.h> calls (memset/memcpy/memmove/
// memcmp) accept MEMBER-ARRAY regions — the shapes FR-74/86 already
// admit as slice ARGUMENTS now also resolve as memset/memcpy REGIONS.
// The region argument reuses the member-array interception exactly
// (`emitrust.member` chain over the root place -> `emitrust.slice_of`
// at the cursor), then the FR-72 element rules pick the helper image
// (i8 -> the historical helpers, ui8 -> the `_u8` family), so the
// emitted helper signature always agrees with the call site. Pinned:
// the DOT root, the ARROW root, a NESTED dot chain, the OFFSET cursor
// forms (`&c->V[k]` runtime-pure and constant), the DECOMPOSED
// (null-compared struct pointer, tinycrypt's ctr_prng uninstantiate)
// root, memcmp in VALUE position, and — the u32 subset — a `unsigned
// int` member array as a memset DESTINATION: memset semantics are
// bytes, and when the byte count is a compile-time constant multiple
// of 4 and the fill byte is a compile-time constant, the word fill
// `b * 0x01010101` is byte-exact (endianness-neutral: all four bytes
// equal), lowered through the new `__emitrust_memset_u32` image.
// SAME-(root, field-path) memcpy/memmove take ONE mutable borrow of
// the member plus both cursors through `copy_within` (memmove's
// overlap-correct semantics, refining C's undefined overlapping
// memcpy) — the naive two-borrow form is rustc E0502; DISJOINT sibling
// fields of one struct keep the legal two-borrow form. memcmp borrows
// shared, so even the same field twice is admitted.

// Input file Inputs/string-fn-member-region/local.c.

// Every requested helper image is emitted exactly once, as safe Rust;
// the u32 fill image walks words but compares BYTE count.

// Input file Inputs/string-fn-member-region/decomposed.c.
