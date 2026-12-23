// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/u32-count.c 2>&1 | FileCheck %s --check-prefix=U32COUNT
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/u32-odd.c 2>&1 | FileCheck %s --check-prefix=U32ODD
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/u32-fill.c 2>&1 | FileCheck %s --check-prefix=U32FILL
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/u32-memcpy.c 2>&1 | FileCheck %s --check-prefix=U32MEMCPY
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/u32-memcmp.c 2>&1 | FileCheck %s --check-prefix=U32MEMCMP
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/impure-index.c 2>&1 | FileCheck %s --check-prefix=IMPURE
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/mixed-member.c 2>&1 | FileCheck %s --check-prefix=MIXEDMEM
// RUN: not emitrust-import-c %S/Inputs/string-fn-member-region-invalid/strcpy-member.c 2>&1 | FileCheck %s --check-prefix=STRCPYMEM

// FR-87 frontier: member-array REGIONS for the hosted byte family cover
// EXACTLY the shapes the helpers can render as byte-exact safe Rust;
// everything else keeps a LOCATED rejection — rejection is a feature,
// and none of these shapes may silently emit code that is wrong or
// fails only downstream. The u32 subset is memset-DESTINATION-only and
// demands compile-time constants: a non-constant (or non-multiple-of-4)
// byte count cannot prove whole-word coverage, a non-constant fill byte
// has no compile-time replicated word (`b * 0x01010101`), and u32
// memcpy/memcmp have no admitted image at all. An IMPURE offset index
// (a call) declines the interception — the single borrow-point
// evaluation would reorder its side effects — and keeps the
// historical decay rejection verbatim. (A BYTE-REGION record's member
// used to reject here too; FR-91 moved that boundary — the member is
// now a WINDOW of the region base, see byte-region-member-window.c —
// so that pin lives in the positive file.) FR-72's element-agreement rule
// composes unchanged: a mixed i8/ui8 member pair has no helper
// signature that fits both. The str*-family stays UNintercepted:
// FR-87 is byte-family-only, so a member char array as a strcpy
// destination keeps the historical rejection. Every wording below is
// pinned verbatim as measured against the built tool.

// A runtime byte count over a u32 member region: word coverage is not
// provable, so the call rejects at import.
// U32COUNT: u32-count.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memset over an unsigned int region requires a constant byte count that is a multiple of 4

// Input file Inputs/string-fn-member-region-invalid/u32-count.c.

// A constant count that is NOT a multiple of 4 would split a word:
// no whole-word fill image covers it.
// U32ODD: u32-odd.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memset over an unsigned int region requires a constant byte count that is a multiple of 4

// Input file Inputs/string-fn-member-region-invalid/u32-odd.c.

// A runtime fill byte has no compile-time replicated word.
// U32FILL: u32-fill.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memset over an unsigned int region requires a constant fill byte

// Input file Inputs/string-fn-member-region-invalid/u32-fill.c.

// u32 member regions are memset-destination-only: memcpy has no
// admitted word image.
// U32MEMCPY: u32-memcpy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: string function argument over an unsigned int region

// Input file Inputs/string-fn-member-region-invalid/u32-memcpy.c.

// ... and neither has memcmp (value position).
// U32MEMCMP: u32-memcmp.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: string function argument over an unsigned int region

// Input file Inputs/string-fn-member-region-invalid/u32-memcmp.c.

// FR-86 purity gate, region position: a function-CALL index cannot be
// evaluated exactly once at the borrow point without reordering its
// side effects, so the interception declines and the historical decay
// rejection fires unchanged.
// IMPURE: impure-index.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (ArrayToPointerDecay)

// Input file Inputs/string-fn-member-region-invalid/impure-index.c.

// FR-72's element-agreement rule composes with member regions: a MIXED
// call (ui8 member destination, i8 char member source — disjoint
// sibling fields, so the aliasing guard admits) still has no helper
// signature both regions satisfy, and rejects at import instead of
// E0308 in the emitted crate.
// MIXEDMEM: mixed-member.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memcpy arguments mix char and unsigned char regions

// Input file Inputs/string-fn-member-region-invalid/mixed-member.c.

// Byte-family-only scope: the str*-family keeps its historical
// frontier — a member char array as a strcpy destination still rejects.
// STRCPYMEM: strcpy-member.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (ArrayToPointerDecay)

// Input file Inputs/string-fn-member-region-invalid/strcpy-member.c.
