// RUN: not emitrust-ast-probe null-argument %S/Inputs/nullable-slice-param-invalid/unguarded.c 2>&1 | FileCheck %s --check-prefix=UNGUARDED
// RUN: emitrust-ast-probe --shape null-argument %S/Inputs/nullable-slice-param-invalid/unguarded.c | FileCheck %s --check-prefix=UNGUARDED-SHAPE
// RUN: not emitrust-import-c %S/Inputs/nullable-slice-param-invalid/arith-outside.c 2>&1 | FileCheck %s --check-prefix=ARITH
// RUN: not emitrust-import-c %S/Inputs/nullable-slice-param-invalid/reassign.c 2>&1 | FileCheck %s --check-prefix=REASSIGN
// RUN: not emitrust-import-c %S/Inputs/nullable-slice-param-invalid/mutable.c 2>&1 | FileCheck %s --check-prefix=MUTABLE
// RUN: not emitrust-import-c %S/Inputs/nullable-slice-param-invalid/char-elem.c 2>&1 | FileCheck %s --check-prefix=CHARELEM
// RUN: not emitrust-import-c --externals-trait %S/Inputs/nullable-slice-param-invalid/decl-only.c %S/Inputs/nullable-slice-param-invalid/decl-only-other.c 2>&1 | FileCheck %s --check-prefix=DECLONLY

// FR-88 frontier: the NULLABLE (Option-wrapped) byte-slice class covers
// EXACTLY the conservative guard-dominance shapes — a `const uint8_t *`
// parameter whose every region use is a byte-family SOURCE under a
// proven null guard. Everything else DECLINES to the historical
// classification, and the decline is what keeps the model sound: a
// declined parameter keeps the statically-non-null fold, so its
// null-constant call sites MUST keep their located rejection verbatim —
// otherwise the folded guard would run the region code against a null
// that was never representable. Each arm here is a decline shape plus
// the None-shaped call site that would have been legal had the
// parameter qualified; the pinned wording is the call-site rejection's.

// A region use OUTSIDE every null guard: the guard cannot dominate a use
// that precedes it, so the parameter declines and the null call site
// rejects.
// UNGUARDED: unguarded.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant in a pointer expression

// Input file Inputs/nullable-slice-param-invalid/unguarded.c. Static
// analysis reports a null pointer reaching memcpy in every spelling, so the
// file passes a third array c and the `null-argument` case makes that
// argument the null pointer constant 0, exactly the AST of the spelling this
// part pins (UNGUARDED-SHAPE).
// UNGUARDED-SHAPE-LABEL: case:
// UNGUARDED-SHAPE: ImplicitCastExpr 'const uint8_t *' prvalue <NullToPointer>
// UNGUARDED-SHAPE-NEXT: IntegerLiteral 'int' prvalue 0
// UNGUARDED-SHAPE-LABEL: parsed:
// UNGUARDED-SHAPE: DeclRefExpr 'uint8_t[8]' lvalue Var 'c'

// Pointer ARITHMETIC on the nullable candidate outside the guard block (a
// walking cursor is a slice-parameter shape, not an Option shape). The C
// stays null-safe through the early return, which the conservative
// guard-dominance shapes do not model, so the parameter still declines.
// ARITH: arith-outside.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant in a pointer expression

// Input file Inputs/nullable-slice-param-invalid/arith-outside.c.

// REASSIGNMENT of the parameter: the pointer acts as a mutable cursor
// variable, which the Option value model cannot represent. The declined
// parameter falls back to the slice class, whose own rebinding rule
// rejects FIRST (in the body, before any call site is reached) — the
// measured decline wording.
// REASSIGN: reassign.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assignment would rebind to a different object

// Input file Inputs/nullable-slice-param-invalid/reassign.c.

// A MUTABLE (non-const) pointee never qualifies this wave:
// `Option<&mut [u8]>` is not Copy, so the per-use-site unwrap model
// would move it. The guarded WRITE shape declines and the null call
// site keeps its rejection.
// MUTABLE: mutable.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant in a pointer expression

// Input file Inputs/nullable-slice-param-invalid/mutable.c.

// A `const char *` (i8) parameter stays outside the class — the
// convention is the u8 byte-region domain (`Option<&[u8]>`); the same
// guarded-memcpy shape over char declines and the null call site keeps
// its rejection.
// CHARELEM: char-elem.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant in a pointer expression

// Input file Inputs/nullable-slice-param-invalid/char-elem.c.

// FR-75 interplay: a DECLARATION-ONLY callee cannot be classified (no
// body to scan), so its requirement signature stays the plain FR-75
// slice — it does NOT grow `Option<&[u8]>` by call-site consensus
// (wrapping by consensus risks multi-TU signature divergence between a
// defining TU and a declaration-only TU) — and a null-constant argument
// to it keeps the located rejection.
// DECLONLY: decl-only.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant in a pointer expression

// Input file Inputs/nullable-slice-param-invalid/decl-only.c.

// Input file Inputs/nullable-slice-param-invalid/decl-only-other.c.
