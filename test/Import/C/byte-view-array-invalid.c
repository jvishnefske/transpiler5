// FR-229 Wave 2 negative space. Wave 2 admits three new shapes at a
// byte-slice argument -- a `memcpy` whose SOURCE is an object
// representation (capability C), the i8/u8 byte-array domain crossing
// (capability D), and the `(unsigned char *)&arr` spelling (capability E)
// -- and this file pins the boundary of each. The positives are
// byte-view-array.c; the Wave 1 boundary is byte-view-invalid.c.
//
// Each pin is here because crossing it would be a MISCOMPILE or a crate
// that does not build, never merely a missing feature:
//
// (1) A PADDED AGGREGATE AS A MEMCPY SOURCE. The `memcpy` path plans the
//     source image with the SAME planner the argument path uses, so the
//     measured indeterminate-padding refusal (`0100000007000000` on a
//     clean stack against `01dddddd07000000` after the frame is dirtied,
//     one binary, one value, two byte strings) covers it identically. This
//     matters more here than at the argument: `memcpy` WRITES those bytes
//     into a real array that the program then reads.
//
// (2) THE SYMMETRY PIN, BOTH AXES. Adding one padding byte to an admitted
//     memcpy-source struct must make it stop qualifying, and widening an
//     admitted `char[]` view to a non-byte element type (`short[]`) must
//     make it stop qualifying. Without a pin on the rejecting side of each
//     pair a later refactor could silently widen the admitted class and
//     nothing would fail.
//
// (3) A GLOBAL ARRAY BASE, both as a view and as a memcpy source. A
//     global's image would be built from a STAGED COPY, so a callee that
//     also touched the global directly would see -- or lose -- the wrong
//     bytes.
//
// (4) AN ESCAPING VIEW OF AN ARRAY. The whole admission premise is that
//     the view does not outlive the argument position; binding it to a
//     pointer is what would break that, and it is already refused. This
//     pin exists so a change to the byte view cannot quietly remove the
//     guard it depends on.
//
// (5) A WRITE THROUGH THE VIEW ON A CALL PATH WITH NO FLUSH POINT. The
//     i8 -> u8 view is a COPY, so a mutable parameter obliges a post-call
//     copy-out. The C++ method-call path has no flush point (Wave 1
//     confirmed RejectionLedger.cpp's note is literally true), so a view
//     there refuses instead of silently dropping the callee's writes.
//
// (6) A PARTIAL VIEW and a PARTIAL memcpy. `(unsigned char *)&raw[1]` and
//     `memcpy(raw, &x, 2)` name a WINDOW of the image, which this wave has
//     no lowering and no test for. They decline and keep their existing
//     located rejections rather than guessing at a windowed copy-out.
//
// (7) A DESTINATION TOO SMALL FOR THE IMAGE. Emitting it would produce
//     constant out-of-range array indices, which rustc rejects outright
//     (`unconditional_panic`) -- the silently-unbuildable class, which is
//     worse than a located refusal, not better.
//
// The last two RUN lines pin the LEDGER TAGS on the two Wave 1 wordings
// Wave 2 reuses. `RejectionLedger.cpp` and `run_realworld.py`'s
// `classify_blocker` are hand-mirrored by contract, and a wording that
// lands in the census's `other` junk bucket is invisible to anyone ranking
// work; reusing an already-mirrored wording is how Wave 2 adds no new
// junk-bucket rows at all.
//
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/memcpy-padded.c 2>&1 | FileCheck %s --check-prefix=PADDED
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/memcpy-symmetry.c 2>&1 | FileCheck %s --check-prefix=SYMPAD
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/short-array.c 2>&1 | FileCheck %s --check-prefix=SYMWIDE
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/global-array.c 2>&1 | FileCheck %s --check-prefix=GARRAY
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/global-memcpy.c 2>&1 | FileCheck %s --check-prefix=GMEMCPY
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/escape-array.c 2>&1 | FileCheck %s --check-prefix=ESCAPE
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/partial-view.c 2>&1 | FileCheck %s --check-prefix=PARTIAL
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/partial-memcpy.c 2>&1 | FileCheck %s --check-prefix=PMEMCPY
// RUN: not emitrust-ast-probe oversized-copy %S/Inputs/byte-view-array-invalid/short-dest.c 2>&1 | FileCheck %s --check-prefix=SHORTDST
// RUN: emitrust-ast-probe --shape oversized-copy %S/Inputs/byte-view-array-invalid/short-dest.c | FileCheck %s --check-prefix=SHORTDST-SHAPE
// RUN: not emitrust-import-c %S/Inputs/byte-view-array-invalid/method-call.cpp 2>&1 | FileCheck %s --check-prefix=METHOD
// RUN: emitrust-cc --recover --emit=import %S/Inputs/byte-view-array-invalid/memcpy-padded.c -o /dev/null 2>&1 | FileCheck %s --check-prefix=TAGPAD
// RUN: emitrust-cc --recover --emit=import %S/Inputs/byte-view-array-invalid/global-array.c -o /dev/null 2>&1 | FileCheck %s --check-prefix=TAGGLOBAL

// Input file Inputs/byte-view-array-invalid/memcpy-padded.c.
// PADDED: memcpy-padded.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: byte view of an aggregate with interior padding

// Input file Inputs/byte-view-array-invalid/memcpy-symmetry.c.
// SYMPAD: memcpy-symmetry.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: byte view of an aggregate with interior padding

// Input file Inputs/byte-view-array-invalid/short-array.c.
// SYMWIDE: short-array.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer expression: CStyleCastExpr

// Input file Inputs/byte-view-array-invalid/global-array.c.
// GARRAY: global-array.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: byte view of the global object 'g'

// Input file Inputs/byte-view-array-invalid/global-memcpy.c.
// GMEMCPY: global-memcpy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: byte view of the global object 'gx'

// Input file Inputs/byte-view-array-invalid/escape-array.c.
// ESCAPE: escape-array.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/byte-view-array-invalid/partial-view.c.
// PARTIAL: partial-view.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer expression: CStyleCastExpr

// Input file Inputs/byte-view-array-invalid/partial-memcpy.c.
// PMEMCPY: partial-memcpy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: the address of a scalar object is not a string region

// Input file Inputs/byte-view-array-invalid/short-dest.c. Static analysis
// reports the overflowing memcpy in every spelling, so the file copies
// sizeof(raw) and emitrust-ast-probe's `oversized-copy` case makes the
// parsed size sizeof(x), 8 bytes (-SHAPE).
// SHORTDST-SHAPE-LABEL: case:
// SHORTDST-SHAPE:         CallExpr 'void *' prvalue
// SHORTDST-SHAPE:           UnaryExprOrTypeTraitExpr 'unsigned long' prvalue
// SHORTDST-SHAPE-NEXT:        ParenExpr 'long long' lvalue
// SHORTDST-SHAPE-NEXT:          DeclRefExpr 'long long' lvalue Var 'x'
// SHORTDST-SHAPE-LABEL: parsed:
// SHORTDST-SHAPE:         CallExpr 'void *' prvalue
// SHORTDST-SHAPE:           UnaryExprOrTypeTraitExpr 'unsigned long' prvalue
// SHORTDST-SHAPE-NEXT:        ParenExpr 'unsigned char[4]' lvalue
// SHORTDST: short-dest.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: 8-byte access at offset 0 runs past the end of 'raw' (4 bytes)

// Input file Inputs/byte-view-array-invalid/method-call.cpp.
// METHOD: method-call.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: byte view with no write-back point for the callee's writes

// Wave 2 adds NO new wording: both tags below are Wave 1 rows, already
// mirrored in `RejectionLedger.cpp` and `run_realworld.py`. `other` here
// would mean the mirrored tables drifted apart and the census can no
// longer rank this family.
// TAGPAD: blocker tabulation (recovered items by tag):
// TAGPAD-NEXT: byte-view-padding 1
// TAGGLOBAL: blocker tabulation (recovered items by tag):
// TAGGLOBAL-NEXT: byte-view-global 1
