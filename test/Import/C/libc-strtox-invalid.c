// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/endptr-member.c 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/endptr-cast.c 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/endptr-global.c 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/endptr-region.c 2>&1 | FileCheck %s --check-prefix=REGION
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/endptr-param.c 2>&1 | FileCheck %s --check-prefix=PARAM
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/strtoll.c 2>&1 | FileCheck %s --check-prefix=STRTOLL
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/strtof.c 2>&1 | FileCheck %s --check-prefix=STRTOF
// RUN: not emitrust-import-c %S/Inputs/libc-strtox-invalid/strtold.c 2>&1 | FileCheck %s --check-prefix=STRTOLD

// FR-234 rung 2 admitted `strtol`/`strtoul`/`strtod` with a NULL `endptr`
// or with `&end` over a DECOMPOSED POINTER LOCAL. This file is the
// boundary of that admission, and it exists for a reason sharper than
// completeness: without an explicit refusal the lowering would simply
// IGNORE an endptr it cannot represent and emit a correct-looking parse
// that never wrote the caller's cursor -- a silent wrong answer, which is
// the one outcome this project forbids outright. Every shape below
// therefore has to REJECT, with a location.
//
// THE FINDING THIS FILE RECORDS, and it corrected the plan: the endptr
// out-parameter is NOT one frontier, it is FOUR, and only two of them
// reach the strto* lowering at all. Rung 1 pinned all four as rejections;
// rung 2 FLIPPED exactly one of them -- `&end` on a LOCAL pointer, which
// used to die in the POINTER REGION ANALYSIS at `taking the address of a
// pointer variable` and now imports (see
// `test/Import/C/libc-strtox-endptr.c` for the shape and
// `test/EndToEnd/libc-strtox-endptr.c` for the byte-diff). The pin moved
// FORWARD; it did not loosen. What is left is everything that still has
// nowhere to put the callee's answer:
//   - a GLOBAL `char *end`, which keeps the CTS-P4 refusal it always had;
//   - a `char **` PARAMETER, outside the cursor-parameter grammar;
//   - a MEMBER address and a CAST, which reach the strto* lowering;
//   - an `end` that walks a DIFFERENT REGION from the parsed string,
//     which is rung 2's own new refusal.

// Input file Inputs/libc-strtox-invalid/endptr-member.c.
// MEMBER: endptr-member.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: strtol with a non-null endptr argument

// Input file Inputs/libc-strtox-invalid/endptr-cast.c.
// CAST: endptr-cast.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: strtod with a non-null endptr argument

// Input file Inputs/libc-strtox-invalid/endptr-global.c.
// GLOBAL: endptr-global.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: taking the address of a pointer variable

// Input file Inputs/libc-strtox-invalid/endptr-region.c.
// REGION: endptr-region.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: strtol endptr must walk the parsed string's region

// Input file Inputs/libc-strtox-invalid/endptr-param.c.
// PARAM: endptr-param.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-to-pointer parameter escapes the cursor-parameter shape

// Input file Inputs/libc-strtox-invalid/strtoll.c.
// STRTOLL: strtoll.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to 'strtoll' declared in a system header; not part of the supported C subset

// Input file Inputs/libc-strtox-invalid/strtof.c.
// STRTOF: strtof.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to 'strtof' declared in a system header; not part of the supported C subset

// Input file Inputs/libc-strtox-invalid/strtold.c.
// STRTOLD: strtold.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to 'strtold' declared in a system header; not part of the supported C subset
