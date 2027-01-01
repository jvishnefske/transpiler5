// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/strlen.c 2>&1 | FileCheck %s --check-prefix=SIG
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/fprintf.c 2>&1 | FileCheck %s --check-prefix=SIG
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/arith.c 2>&1 | FileCheck %s --check-prefix=SIG
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/ordered-argv.c 2>&1 | FileCheck %s --check-prefix=SIG
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/nullcmp.c 2>&1 | FileCheck %s --check-prefix=SIG
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/own-strtol.c 2>&1 | FileCheck %s --check-prefix=OWN
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/deref.c 2>&1 | FileCheck %s --check-prefix=DEREF
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/write.c 2>&1 | FileCheck %s --check-prefix=WRITE
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/join.c 2>&1 | FileCheck %s --check-prefix=JOIN
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/nullinit.c 2>&1 | FileCheck %s --check-prefix=NULLINIT
// RUN: not emitrust-import-c %S/Inputs/main-argv-strtox-invalid/ordered-end.c 2>&1 | FileCheck %s --check-prefix=ORDERED
// RUN: emitrust-cc --emit=rust --recover %S/Inputs/main-argv-strtox-invalid/ordered-end.c -o - 2>&1 \
// RUN:   | FileCheck %s --check-prefix=RECOVER

// FR-234 rung 3 pinned the frontier the widening STOPS at. The admission
// grammar (`argvUseAdmitted`) is ALL-OR-NOTHING: one unadmitted use
// abandons the whole table and the historical signature-time rejection
// stands. That makes every line below a correctness pin rather than a
// taste pin -- a use that slipped into the admitted set without a
// lowering would not be a located refusal, it would be a SILENT change to
// whether `main` imports at all and to what it imports as.
//
// TWO DISTINCT FAILURE ADDRESSES, and the split is the point:
//
//   A  AN ARGV USE OUTSIDE FORMS 1 AND 2 keeps the C99-43 C3 rejection at
//      the SIGNATURE, wording and ledger tag (`{"use of main's argv",
//      "argv"}`) byte-identical to before rung 3. `strlen(argv[i])`,
//      `fprintf(stderr, "%s", argv[i])`, `argv[i] + k` and an ORDERED
//      comparison against `argv[i]` are the four forms the argv survey
//      found in the corpus and rung 3 deliberately did not take; a
//      project-supplied `strtol` is the fifth (the admission is
//      definition-less-callee only, so a body-bearing `strtol` gets an
//      ordinary call to its own code).
//
//      `argv[i] == NULL` is here for a REASON, not for scope: `argv[argc]`
//      IS a null pointer (C 5.1.2.2.1p2), so the test has a real runtime
//      answer, while the argv decomposition carries no null state and
//      would fold it to a constant -- the WRONG constant at `i == argc`.
//      Admitting it would have been a miscompile, and it also holds
//      `test/Import/C/main-args.c`'s `argv[0] != 0` pin in place.
//
//   B  A POINTER INTO AN ARGV ARGUMENT used outside the endptr identity
//      test rejects AT THE USE, because such a program mentions argv only
//      in forms 1 and 2 and therefore DOES get an argv table. A
//      dereference, a write-through, a join with another object, a null
//      binding and an ordered comparison each get their own located
//      wording. These are a NEW refusal class and carry a new ledger
//      needle (`{"main's argv", "argv-pointer"}`, mirrored into
//      `test/RealWorld/run_realworld.py`) so the census ranks them as the
//      separate piece of work they are instead of dropping them into
//      `other`.
//
// The ordered-comparison case has both spellings on purpose: against
// `argv[i]` it is form A (the grammar never admits it), while between two
// endptrs it is form B (neither operand mentions argv, so the program is
// admitted and the refusal has to come from the comparison lowering).
// `--recover` on that one pins FR-52's marker contract for the new class.

// SIG: error: unsupported: use of main's argv parameter (command-line argument values are not modeled)

// Input file Inputs/main-argv-strtox-invalid/strlen.c.

// Input file Inputs/main-argv-strtox-invalid/fprintf.c.

// Input file Inputs/main-argv-strtox-invalid/arith.c.

// Input file Inputs/main-argv-strtox-invalid/ordered-argv.c.

// Input file Inputs/main-argv-strtox-invalid/nullcmp.c.

// Input file Inputs/main-argv-strtox-invalid/own-strtol.c.
// OWN: error: unsupported: pointer-to-pointer parameter escapes the cursor-parameter shape

// Input file Inputs/main-argv-strtox-invalid/deref.c.
// DEREF: error: unsupported: dereference of a pointer into main's argv

// Input file Inputs/main-argv-strtox-invalid/write.c.
// WRITE: error: unsupported: write through a pointer into main's argv

// Input file Inputs/main-argv-strtox-invalid/join.c.
// JOIN: error: unsupported: pointer joins main's argv with another object into one region

// Input file Inputs/main-argv-strtox-invalid/nullinit.c.
// NULLINIT: error: unsupported: null pointer constant assigned to a pointer into main's argv

// Input file Inputs/main-argv-strtox-invalid/ordered-end.c.
// ORDERED: error: unsupported: ordered comparison of pointers into main's argv
// FR-52's marker contract for the new class: a located warning plus a stub
// that fails loudly rather than an emitted wrong answer.
// RECOVER: warning: unsupported: ordered comparison of pointers into main's argv (recovered: emitted an unimplemented!() stub with the mapped signature)
// RECOVER: unimplemented!("unsupported: ordered comparison of pointers into main's argv")
