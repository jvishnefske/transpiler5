// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-long-double.c 2>&1 | FileCheck %s --check-prefix=LONGDOUBLE
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-lc.c 2>&1 | FileCheck %s --check-prefix=LENGTHLC
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/type-float.c 2>&1 | FileCheck %s --check-prefix=TYPEFLOAT
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/type-double.c 2>&1 | FileCheck %s --check-prefix=TYPEDOUBLE
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-string.c 2>&1 | FileCheck %s --check-prefix=STR
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-i.c 2>&1 | FileCheck %s --check-prefix=CONVI
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-x.c 2>&1 | FileCheck %s --check-prefix=CONVX
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-o.c 2>&1 | FileCheck %s --check-prefix=CONVO
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-p.c 2>&1 | FileCheck %s --check-prefix=CONVP
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-n.c 2>&1 | FileCheck %s --check-prefix=CONVN
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-set.c 2>&1 | FileCheck %s --check-prefix=CONVSET
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-percent.c 2>&1 | FileCheck %s --check-prefix=PERCENT
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/conv-trailing.c 2>&1 | FileCheck %s --check-prefix=TRAILING
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/width.c 2>&1 | FileCheck %s --check-prefix=WIDTH
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/suppress.c 2>&1 | FileCheck %s --check-prefix=SUPPRESS
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/length-l.c 2>&1 | FileCheck %s --check-prefix=LENGTHL
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/length-h.c 2>&1 | FileCheck %s --check-prefix=LENGTHH
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/nonliteral.c 2>&1 | FileCheck %s --check-prefix=NONLIT
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/literal-match.c 2>&1 | FileCheck %s --check-prefix=LITMATCH
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/count-mismatch.c 2>&1 | FileCheck %s --check-prefix=COUNT
// RUN: not emitrust-ast-probe scanf-count-extra %S/Inputs/stdin-scan-invalid/count-extra.c 2>&1 | FileCheck %s --check-prefix=EXTRA
// RUN: emitrust-ast-probe --twin scanf-count-extra %S/Inputs/stdin-scan-invalid/count-extra.c | FileCheck %s --check-prefix=EXTRA-TWIN
// RUN: emitrust-ast-probe --shape scanf-count-extra %S/Inputs/stdin-scan-invalid/count-extra.c | FileCheck %s --check-prefix=EXTRA-SHAPE
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/sscanf.c 2>&1 | FileCheck %s --check-prefix=SSCANF
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/arg-element.c 2>&1 | FileCheck %s --check-prefix=ARGELEM
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/arg-field.c 2>&1 | FileCheck %s --check-prefix=ARGFIELD
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/arg-global.c 2>&1 | FileCheck %s --check-prefix=ARGGLOBAL
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/arg-pointer.c 2>&1 | FileCheck %s --check-prefix=ARGPTR
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/arg-cast.c 2>&1 | FileCheck %s --check-prefix=ARGCAST
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/type-long.c 2>&1 | FileCheck %s --check-prefix=TYPELONG
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/type-unsigned.c 2>&1 | FileCheck %s --check-prefix=TYPEU
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/type-char.c 2>&1 | FileCheck %s --check-prefix=TYPEC
// RUN: not emitrust-import-c %S/Inputs/stdin-scan-invalid/fscanf-stream.c 2>&1 | FileCheck %s --check-prefix=FSCANFSTREAM

// FR-183 (standard input): the ADMITTED scanf grammar is deliberately tiny --
// a definition-less `scanf`, or `fscanf` on the literal `stdin`; an ordinary
// string-literal format of printable ASCII; directives exactly whitespace
// runs, `%d`, `%u`, `%c` and the float family `%a %e %f %g` (with an
// optional `l` selecting `double`), with NO other length modifier, no field
// width, no assignment-suppressing `*` and NO literal-match characters; one
// conversion per variadic argument; and every argument `&L` for a
// function-local scalar of exactly the matching type. Everything outside
// that is a LOCATED rejection, pinned below, because a scanf that silently
// diverged on malformed input is exactly the miscompile class this repo
// forbids.
//
// THE FLOAT PIN MOVED FORWARD, it did not loosen. FR-183 refused `%f`/`%lf`
// because glibc's float grammar accepts hex floats (`0x1p3` is 8) and
// `nan(1)`, which Rust's `parse` does not, and measured the conversion worth
// zero corpus cases at the time. Two corpus programs have since been
// measured to need it -- and they print the float's RAW BYTES, so only a
// bit-exact parse passes. The decimal/`inf`/`nan` subset IS bit-exact
// (both glibc's `strtof` and Rust's `f32` parser are correctly rounded), so
// it is now admitted; the two forms Rust cannot reproduce arrive from
// RUNTIME stdin and so cannot be refused here at all -- they are a loud
// runtime panic, pinned in `test/EndToEnd/stdin-scan-float.c`. What stays a
// COMPILE-TIME rejection is everything below: `%Lf` (long double is x87
// 80-bit and has no bit-exact Rust parser), every non-float use of a length
// modifier, and an argument whose type is not the conversion's own.
//
// `&arr[i]` must likewise STAY rejected: an element address routes through
// the FR-40 owner rewrite, which cannot apply to a `call_opaque` helper
// argument.
//
// The wordings below are authored by this RED phase and are binding on GREEN.

// Input file Inputs/stdin-scan-invalid/conv-long-double.c.
// LONGDOUBLE: conv-long-double.c:7:3: error: unsupported: scanf length modifier in '%Lf'

// Input file Inputs/stdin-scan-invalid/conv-lc.c.
// LENGTHLC: conv-lc.c:7:3: error: unsupported: scanf length modifier in '%lc'

// Input file Inputs/stdin-scan-invalid/conv-string.c.
// STR: conv-string.c:4:3: error: unsupported: scanf conversion '%s' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-i.c.
// CONVI: conv-i.c:4:3: error: unsupported: scanf conversion '%i' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-x.c.
// CONVX: conv-x.c:4:3: error: unsupported: scanf conversion '%x' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-o.c.
// CONVO: conv-o.c:4:3: error: unsupported: scanf conversion '%o' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-p.c.
// CONVP: conv-p.c:4:3: error: unsupported: scanf conversion '%p' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-n.c.
// CONVN: conv-n.c:4:3: error: unsupported: scanf conversion '%n' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-set.c.
// CONVSET: conv-set.c:4:3: error: unsupported: scanf conversion '%[' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-percent.c.
// PERCENT: conv-percent.c:4:3: error: unsupported: scanf conversion '%%' (only %d, %u, %c and %a/%e/%f/%g are supported)

// Input file Inputs/stdin-scan-invalid/conv-trailing.c.
// TRAILING: conv-trailing.c:4:3: error: unsupported: trailing '%' in a scanf format

// Input file Inputs/stdin-scan-invalid/width.c.
// WIDTH: width.c:4:3: error: unsupported: scanf field width in '%3d'

// Input file Inputs/stdin-scan-invalid/suppress.c.
// SUPPRESS: suppress.c:4:3: error: unsupported: scanf assignment suppression in '%*d'

// Input file Inputs/stdin-scan-invalid/length-l.c.
// LENGTHL: length-l.c:4:3: error: unsupported: scanf length modifier in '%ld'

// Input file Inputs/stdin-scan-invalid/length-h.c.
// LENGTHH: length-h.c:4:3: error: unsupported: scanf length modifier in '%hd'

// Input file Inputs/stdin-scan-invalid/nonliteral.c. The format is a
// const pointer to a literal: the compiler can still check it, but the
// importer reads only a literal written at the call.
// NONLIT: nonliteral.c:5:3: error: unsupported: scanf format must be an ordinary string literal

// Input file Inputs/stdin-scan-invalid/literal-match.c.
// LITMATCH: literal-match.c:4:3: error: unsupported: literal-match character 'x' in a scanf format

// Input file Inputs/stdin-scan-invalid/count-mismatch.c.
// COUNT: count-mismatch.c:4:3: error: unsupported: scanf conversion count does not match the argument count

// Input file Inputs/stdin-scan-invalid/count-extra.c. Static analysis
// reports an argument the format does not use in every spelling, so the
// file passes two arguments to "%d %d" and emitrust-ast-probe's
// `scanf-count-extra` case shortens the parsed format to "%d" (-SHAPE);
// --twin shows the matching call is accepted.
// EXTRA-TWIN: func.func @c_main
// EXTRA-SHAPE-LABEL: case:
// EXTRA-SHAPE:         StringLiteral 'char[3]' lvalue "%d"
// EXTRA-SHAPE-LABEL: parsed:
// EXTRA-SHAPE:         StringLiteral 'char[6]' lvalue "%d %d"
// EXTRA: count-extra.c:5:3: error: unsupported: scanf conversion count does not match the argument count

// Input file Inputs/stdin-scan-invalid/sscanf.c.
// SSCANF: sscanf.c:6:3: error: unsupported: 'sscanf' (only scanf and fscanf on stdin are supported)

// Input file Inputs/stdin-scan-invalid/arg-element.c.
// ARGELEM: arg-element.c:4:15: error: unsupported: a scanf argument must be the address of a function-local scalar variable

// Input file Inputs/stdin-scan-invalid/arg-field.c.
// ARGFIELD: arg-field.c:7:15: error: unsupported: a scanf argument must be the address of a function-local scalar variable

// Input file Inputs/stdin-scan-invalid/arg-global.c.
// ARGGLOBAL: arg-global.c:4:15: error: unsupported: a scanf argument must be the address of a function-local scalar variable

// Input file Inputs/stdin-scan-invalid/arg-pointer.c.
// ARGPTR: arg-pointer.c:5:15: error: unsupported: a scanf argument must be the address of a function-local scalar variable

// Input file Inputs/stdin-scan-invalid/arg-cast.c. A cast around the
// address (int * to unsigned *, the type %u stores through) hides the
// variable just the same.
// ARGCAST: arg-cast.c:4:15: error: unsupported: a scanf argument must be the address of a function-local scalar variable

// Input file Inputs/stdin-scan-invalid/type-long.c.
// TYPELONG: type-long.c:4:15: error: unsupported: scanf conversion '%d' requires an 'int' argument

// Input file Inputs/stdin-scan-invalid/type-unsigned.c.
// TYPEU: type-unsigned.c:4:15: error: unsupported: scanf conversion '%u' requires an 'unsigned int' argument

// Input file Inputs/stdin-scan-invalid/type-char.c.
// TYPEC: type-char.c:4:15: error: unsupported: scanf conversion '%c' requires a character argument

// Input file Inputs/stdin-scan-invalid/type-float.c.
// TYPEFLOAT: type-float.c:7:15: error: unsupported: scanf conversion '%f' requires a 'float' argument

// Input file Inputs/stdin-scan-invalid/type-double.c.
// TYPEDOUBLE: type-double.c:4:16: error: unsupported: scanf conversion '%lf' requires a 'double' argument

// Input file Inputs/stdin-scan-invalid/fscanf-stream.c.
// FSCANFSTREAM: fscanf-stream.c:7:10: error: unsupported: fscanf on a FILE* stream other than stdin
