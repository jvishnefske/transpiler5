// RUN: split-file %s %t
// RUN: not emitrust-import-c %t/utf16.c 2>&1 | FileCheck %s --check-prefix=UTF16
// RUN: not emitrust-import-c %t/utf32.c 2>&1 | FileCheck %s --check-prefix=UTF32
// RUN: not emitrust-ast-probe multichar-constant %t/multichar.c 2>&1 | FileCheck %s --check-prefix=MULTI
// RUN: emitrust-ast-probe --twin multichar-constant %t/multichar.c | FileCheck %s --check-prefix=MULTI-TWIN
// RUN: emitrust-ast-probe --shape multichar-constant %t/multichar.c | FileCheck %s --check-prefix=MULTI-SHAPE
// RUN: not emitrust-import-c %t/nonascii.c 2>&1 | FileCheck %s --check-prefix=NONASCII

// C99-4 boundaries: ordinary and wide character constants are in the
// supported subset (both are int-typed rvalues on this target); Unicode
// constants carry charN_t types outside the model, and multi-character
// constants have implementation-defined values; each rejected shape
// keeps a located diagnostic.
//
// Static analysis reports a multi-character constant in every spelling,
// so multichar.c spells the single constant 'a' and emitrust-ast-probe's
// `multichar-constant` case gives that literal the value clang computes
// for 'ab' ('a' * 256 + 'b' = 24930, the -SHAPE check), which is all the
// importer reads; --twin shows 'a' itself is accepted.

//--- utf16.c
int main(void) { return u'a'; }
// UTF16: utf16.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: Unicode character constant

//--- utf32.c
int main(void) { return U'a'; }
// UTF32: utf32.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: Unicode character constant

//--- multichar.c
int main(void) { return 'a'; }
// MULTI: multichar.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: multi-character constant
// MULTI-TWIN: arith.constant 97 : i32
// MULTI-SHAPE-LABEL: case:
// MULTI-SHAPE:         CharacterLiteral 'int' prvalue 24930
// MULTI-SHAPE-LABEL: parsed:
// MULTI-SHAPE:         CharacterLiteral 'int' prvalue 97

//--- nonascii.c
// A multibyte source character ('é' is two UTF-8 bytes) is rejected by
// the clang frontend itself before import ("character too large for
// enclosing character literal type"), so no non-ASCII byte ever reaches
// the importer through an ordinary character constant.
int main(void) { return 'é'; }
// NONASCII: nonascii.c:{{[0-9]+}}:{{[0-9]+}}: error: character too large for enclosing character literal type
