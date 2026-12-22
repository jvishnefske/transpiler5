// RUN: not emitrust-import-c %S/Inputs/string-fn-slice-param-invalid/const-dest.c 2>&1 | FileCheck %s --check-prefix=CONSTDEST
// RUN: not emitrust-import-c %S/Inputs/string-fn-slice-param-invalid/same-param.c 2>&1 | FileCheck %s --check-prefix=SAMEPARAM
// RUN: not emitrust-import-c %S/Inputs/string-fn-slice-param-invalid/mixed-elem.c 2>&1 | FileCheck %s --check-prefix=MIXED
// RUN: not emitrust-import-c %S/Inputs/string-fn-slice-param-invalid/mixed-literal.c 2>&1 | FileCheck %s --check-prefix=MIXEDLIT
// RUN: not emitrust-import-c %S/Inputs/string-fn-slice-param-invalid/u8-strlen.c 2>&1 | FileCheck %s --check-prefix=U8STRLEN
// RUN: not emitrust-import-c %S/Inputs/string-fn-slice-param-invalid/u8-strcpy.c 2>&1 | FileCheck %s --check-prefix=U8STRCPY

// FR-72 frontier: byte-slice PARAMETERS as string-function regions cover
// EXACTLY the shapes the helpers can render as safe, element-agreeing
// Rust. Everything else keeps a located rejection — rejection is a
// feature, and none of these shapes may silently emit code that only
// fails (or worse, differs) downstream: a shared (const) parameter as a
// mutable destination would be rustc E0596 only after emission; a
// same-parameter memcpy src/dst pair is C UB the distinct-param
// convention cannot certify (arrays keep their provable-same-base
// `copy_within` refinement — parameters have no provable extent); a
// MIXED i8/ui8 call has no helper signature both regions satisfy; and
// the str*-family/strchr/atoi helpers are i8-typed, so a ui8 region
// there would be rustc E0308 after emission. Every callee is called with
// TWO distinct arrays so the FR-40 owner lift stays out of the way and
// the pinned wording is the slice-PARAMETER path's.

// A shared byte-slice parameter (`const uint8_t *`, borrowed `&[u8]`)
// can only be a SOURCE region; as the memset destination it rejects at
// import instead of failing borrowck in the emitted crate.
// CONSTDEST: const-dest.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: a shared byte-slice parameter cannot be a mutable string argument

// Input file Inputs/string-fn-slice-param-invalid/const-dest.c.

// memcpy with source and destination in the SAME parameter: overlapping
// memcpy is C UB, and unlike two array cursors the parameter's extent is
// not provable, so the array-only copy_within refinement does not apply.
// SAMEPARAM: same-param.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memcpy source and destination point into the same slice parameter 'p'

// Input file Inputs/string-fn-slice-param-invalid/same-param.c.

// A MIXED-element call (ui8 destination, i8 source): no helper signature
// fits both regions, so the call rejects at import instead of E0308 in
// the emitted crate.
// MIXED: mixed-elem.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memcpy arguments mix char and unsigned char regions

// Input file Inputs/string-fn-slice-param-invalid/mixed-elem.c.

// The same mixed rule when the i8 region is a string LITERAL backing
// (literal backings are i8 by the C99-28 model).
// MIXEDLIT: mixed-literal.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memcmp arguments mix char and unsigned char regions

// Input file Inputs/string-fn-slice-param-invalid/mixed-literal.c.

// The str*-family (and strchr/atoi/strlen) helpers stay i8-typed: a ui8
// region argument keeps a located rejection.
// U8STRLEN: u8-strlen.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: string function argument over an unsigned char region

// Input file Inputs/string-fn-slice-param-invalid/u8-strlen.c.

// Statement-position spelling of the same i8-only rule (strcpy).
// U8STRCPY: u8-strcpy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: string function argument over an unsigned char region

// Input file Inputs/string-fn-slice-param-invalid/u8-strcpy.c.
