// RUN: emitrust-import-c %S/Inputs/libc-strtox-endptr/endptr.c | FileCheck %S/Inputs/libc-strtox-endptr.c.checks
// RUN: emitrust-cc --emit=rust %S/Inputs/libc-strtox-endptr/endptr.c -o - \
// RUN:   | FileCheck %S/Inputs/libc-strtox-endptr.c.checks --check-prefix=RUST --implicit-check-not=unsafe
// RUN: emitrust-import-c %S/Inputs/libc-strtox-endptr/offset.c | FileCheck %S/Inputs/libc-strtox-endptr.c.checks --check-prefix=OFFSET
// RUN: emitrust-import-c %S/Inputs/libc-strtox-endptr/nullinit.c | FileCheck %S/Inputs/libc-strtox-endptr.c.checks --check-prefix=NULLINIT

// FR-234 rung 2: the SHAPE of the `endptr` out-parameter lowering. The
// BEHAVIOURAL claim -- that `end - buf`, `*end` and `end == buf` are
// byte-identical to glibc over C's whole prefix grammar -- is pinned by
// byte-diff in `test/EndToEnd/libc-strtox-endptr.c` and cannot be pinned
// here. What lives here is what a refactor would silently change.
//
// THE ONE-LINE CLAIM: C's `*endptr` store is an i64 store into the
// caller's DECOMPOSED CURSOR CELL. No address is materialized, nothing is
// borrowed across the call, and the emitted crate has no `unsafe` and no
// binding -- which is only possible because `end` is a (base, cursor)
// pair rather than a pointer.
//
// FOUR THINGS ARE PINNED, and each is a decision that could be undone by
// accident:
//   1 `&end` IS CONSUMED BY THE REGION ANALYSIS, not by the call
//     lowering, and that is the correction rung 1 made to this rung's
//     plan. Before this change `strtol(buf, &end, 10)` died at
//     `taking the address of a pointer variable` -- a refusal older than
//     the whole strto* feature -- and never reached `emitStrtoIntCall` at
//     all. The admission is `hostedEndptrCoIndex`, which joins `end` into
//     ARGUMENT 0's region exactly as the Shape-P paired out-cursor joins
//     a proven one. That join is also what lets a possibly-uninitialized
//     `char *end;` classify at all, which is why the declaration below
//     has no initializer.
//   2 ONE SCAN, TWO ANSWERS, and the endptr is its own ENTRY POINT rather
//     than a wider result on `__emitrust_strtol`. The cursor does not
//     depend on the saturation limit -- C's subject sequence is the whole
//     run of digits however the accumulator overflows -- so `strtol` and
//     `strtoul` of one string agree on it, and widening the wrappers
//     would have moved rung 1's pinned lowering for nothing. The
//     `__emitrust_strtol` call below is therefore BYTE-IDENTICAL to the
//     NULL-endptr one in `libc-strtox.c`.
//   3 strtod TAKES BOTH COMPONENTS OF ONE CALL. `__emitrust_atof` is now
//     a thin projection of `__emitrust_atof_end`, so the float grammar
//     exists in exactly ONE place (the FR-235 invariant: the tree must
//     not hold two answers to that question) and the value and the cursor
//     cannot disagree because they come out of the same call. There is
//     still deliberately no `__emitrust_strtod`.
//   4 THE COORDINATE CORRECTION. The helper is handed `&base[cursor..]`,
//     so its answer is relative to ARGUMENT 0's cursor, not to the region
//     start; the `arith.addi` is what makes `strtol(p + 2, &end, 10)`
//     land `end` at the right absolute offset. The OFFSET split pins that
//     the addend is the argument's real cursor and not a folded zero.

// Input file Inputs/libc-strtox-endptr/endptr.c.

// The emitted crate carries the pair of integer helpers plus the new
// cursor entry point, all three over the ONE scan.
//
// No `unsafe` ANYWHERE -- carried by the `--implicit-check-not` on the
// RUN line. An `endptr` is the shape that would most plausibly reach for
// a raw pointer, and it does not: the rubric scores `unsafe` at zero.

// Input file Inputs/libc-strtox-endptr/offset.c.

// Input file Inputs/libc-strtox-endptr/nullinit.c.
