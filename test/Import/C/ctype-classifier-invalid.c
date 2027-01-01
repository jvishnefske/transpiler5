// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/value.c 2>&1 | FileCheck %s --check-prefix=VALUE
// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/printed.c 2>&1 | FileCheck %s --check-prefix=PRINTED
// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/compared.c 2>&1 | FileCheck %s --check-prefix=COMPARED
// RUN: emitrust-cc --emit=import --recover %S/Inputs/ctype-classifier-invalid/combined-mask.c -o - 2>&1 \
// RUN:   | FileCheck %s --check-prefix=COMBINED
// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/tolower.c 2>&1 | FileCheck %s --check-prefix=TOLOWER
// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/toupper.c 2>&1 | FileCheck %s --check-prefix=TOUPPER
// RUN: emitrust-cc --emit=import --recover %S/Inputs/ctype-classifier-invalid/tolower-table.c -o - 2>&1 \
// RUN:   | FileCheck %s --check-prefix=TOLOWER-TABLE
// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/setlocale.c 2>&1 \
// RUN:   | FileCheck %s --check-prefix=SETLOCALE
// RUN: not emitrust-import-c %S/Inputs/ctype-classifier-invalid/uselocale.c 2>&1 \
// RUN:   | FileCheck %s --check-prefix=USELOCALE
// RUN: emitrust-cc --emit=import --recover %S/Inputs/ctype-classifier-invalid/setlocale.c -o - 2>&1 \
// RUN:   | FileCheck %s --check-prefix=LEDGER

// FR-129 half (b): the FRONTIER of the admitted <ctype.h> classifiers.
// Half (b) admits the classifier family in BOOLEAN CONTEXT ONLY, because
// glibc's macro yields the `_IS*` MASK and C promises only "nonzero if
// true" -- a program that prints `isspace(' ')` prints 8192, so an image
// returning `bool` would be a MISCOMPILE outside boolean context. This file
// pins that everything outside the admitted set still fails LOUDLY and
// LOCATED, so nothing can silently emit wrong code:
//
//   * a classifier whose VALUE is used (an initializer, a printf argument,
//     an operand of `==`),
//   * a mask that is not exactly one classifier bit,
//   * `tolower`/`toupper`, which do not have this shape at all,
//   * ANY classifier in a translation unit that installs a locale, since
//     the ASCII image was measured only in the "C" locale.
//
// Every wording here was probed from the built tool, not guessed. The two
// hand-written table shapes run under `--recover` for the reason the
// half-(a) test records: the accessor's own declaration is rejected first
// (a pointer return type), so the body-level wording is reachable only
// under recovery.

// Input file Inputs/ctype-classifier-invalid/value.c.
// The mask escapes into an int: this is the case the admission is narrowed
// to exclude, and it must stay rejected on the CAUSE, not on a generic
// pointer-cast mechanism.
// VALUE: value.c:3:11: error: unsupported: locale ctype table lookup through '__ctype_b_loc' (the <ctype.h> classifiers are macros over a locale table)

// Input file Inputs/ctype-classifier-invalid/printed.c.
// PRINTED: printed.c:3:42: error: unsupported: locale ctype table lookup through '__ctype_b_loc' (the <ctype.h> classifiers are macros over a locale table)

// Input file Inputs/ctype-classifier-invalid/compared.c.
// A COMPARISON is not one of the admitted boolean contexts. `== 0` happens
// to be truth-preserving, but `== 8192` would silently become false and
// `== 1` silently true; the admission does not try to tell those apart, and
// rejection is the safe direction.
// COMPARED: compared.c:3:7: error: unsupported: locale ctype table lookup through '__ctype_b_loc' (the <ctype.h> classifiers are macros over a locale table)

// Input file Inputs/ctype-classifier-invalid/combined-mask.c.
// COMBINED: combined-mask.c:6:7: warning: unsupported: locale ctype table lookup through '__ctype_b_loc' (the <ctype.h> classifiers are macros over a locale table)

// Input file Inputs/ctype-classifier-invalid/tolower.c.
// `tolower` is NOT a classifier and does not have the `table & MASK` shape:
// glibc declares it as a real function (and, under __USE_EXTERN_INLINES,
// wraps it in a statement expression that CALLS that function). It stays
// rejected, located, on the system-header front.
// TOLOWER: tolower.c:2:30: error: unsupported: call to 'tolower' declared in a system header; not part of the supported C subset

// Input file Inputs/ctype-classifier-invalid/toupper.c.
// TOUPPER: toupper.c:2:30: error: unsupported: call to 'toupper' declared in a system header; not part of the supported C subset

// Input file Inputs/ctype-classifier-invalid/tolower-table.c.
// TOLOWER-TABLE: tolower-table.c:6:7: warning: unsupported: locale ctype table lookup through '__ctype_tolower_loc' (the <ctype.h> classifiers are macros over a locale table)

// Input file Inputs/ctype-classifier-invalid/setlocale.c.
// The C locale is what the ASCII equivalence was measured in. A translation
// unit that INSTALLS a locale invalidates it, so every classifier in the TU
// is fenced back to a located rejection -- including this one, which sits in
// a different function from the setlocale call and is a perfectly ordinary
// boolean context.
// SETLOCALE: setlocale.c:4:7: error: unsupported: <ctype.h> classifier in a translation unit that calls 'setlocale' (the ASCII image is measured only in the "C" locale)
// LEDGER: [ctype-locale] unsupported: <ctype.h> classifier in a translation unit that calls 'setlocale'

// Input file Inputs/ctype-classifier-invalid/uselocale.c.
// `uselocale` installs a locale for the calling thread; same fence.
// USELOCALE: uselocale.c:5:7: error: unsupported: <ctype.h> classifier in a translation unit that calls 'uselocale' (the ASCII image is measured only in the "C" locale)
