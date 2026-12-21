// RUN: emitrust-import-c %S/Inputs/main-argv-strtox/subject.c | FileCheck %S/Inputs/main-argv-strtox.c.checks
// RUN: emitrust-cc --emit=rust %S/Inputs/main-argv-strtox/subject.c -o - \
// RUN:   | FileCheck %S/Inputs/main-argv-strtox.c.checks --check-prefix=RUST --implicit-check-not=unsafe
// RUN: emitrust-import-c %S/Inputs/main-argv-strtox/rebind.c | FileCheck %S/Inputs/main-argv-strtox.c.checks --check-prefix=REBIND
// RUN: emitrust-import-c %S/Inputs/main-argv-strtox/nullend.c | FileCheck %S/Inputs/main-argv-strtox.c.checks --check-prefix=NULLEND

// FR-234 rung 3: the SHAPE of `main`'s argv as the subject string of a
// hosted conversion. The BEHAVIOURAL claim -- that the value, the cursor
// and every `end == argv[i]` answer are byte-identical to the clang native
// over real argument vectors -- is pinned by byte-diff in
// `test/EndToEnd/argv-strtox-endptr.c` and cannot be pinned here. What
// lives here is what a refactor would silently change.
//
// THE ONE-LINE CLAIM: an argv argument is a CHAR REGION like any other,
// and a pointer into it is a (WHICH ARGUMENT, byte offset) PAIR. The
// question rung 3 turned on was whether `emitrust.argv_arg`'s
// `&Vec<i8>`-backed borrow and the char-region channel's slice were the
// same representation or two. They are the SAME: `argv_arg` already hands
// back `!emitrust.ref<!emitrust.slice<i8>>`, which is exactly what
// `__emitrust_strtol` takes, so this is an ADAPTER (deref to a slice
// place, reslice at the region cursor) and not a new representation.
//
// FOUR THINGS ARE PINNED, and each is a decision that could be undone:
//   1 THE ADAPTER, not a bespoke argv call path: `argv_arg` -> `deref` ->
//     `slice_of` -> the SAME `__emitrust_strtol`/`__emitrust_strto_end`
//     pair rung 1 and rung 2 emit for a local `char buf[N]`. If a future
//     change gave argv its own helper the float/integer grammars would
//     have two homes again, which is the failure FR-235 exists to prevent.
//   2 THE ARGUMENT INDEX IS RUNTIME STATE -- a SECOND `memref<i64>` cell
//     next to the cursor cell. argv is a run of DISJOINT objects, so a
//     pointer into it cannot be modelled as a bare cursor: at offset 0 a
//     cursor alone cannot tell `argv[1]` from `argv[2]`, and every corpus
//     program's no-conversion test sits exactly there. The `andi` of the
//     index test and the cursor test below IS that fact.
//   3 THE INDEX EXPRESSION IS EVALUATED ONCE per use and shared between
//     the borrow and the identity, so a non-constant index (`argv[argc-1]`
//     here, deliberately not a literal) can never have the two disagree.
//   4 NO `unsafe` AND NO BINDING. The table arrives as `&[Vec<i8>]` and
//     every use borrows a slice of one element; nothing is raw, nothing
//     escapes, and the rubric scores `unsafe` at zero.

// Input file Inputs/main-argv-strtox/subject.c.

// The emitted crate takes the table by shared borrow and reslices one
// element per use; nothing raw, nothing escaping (point 4). No `unsafe`
// ANYWHERE -- carried by the `--implicit-check-not` on the RUN line.

// Input file Inputs/main-argv-strtox/rebind.c.
// Two borrows, two scans, and the selector cell is stored twice.

// Input file Inputs/main-argv-strtox/nullend.c.
