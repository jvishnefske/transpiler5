// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/shortest-float.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=SHORTEST
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/signed-hex.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=SIGNEDHEX
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/hash-hex.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=HASHHEX
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/alt-bare-prec.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=ALTPREC
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/centre.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=CENTRE
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/fill.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=FILL
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/dyn-width.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=DYNWIDTH
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/bool.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=BOOL
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/char-c-int.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=CHARC
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/unsigned-sign.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=USIGN
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/long-double.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=LDOUBLE
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/locale.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=LOCALE
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/binary.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=BINARY
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/reorder-effect.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=REORDER
// RUN: not emitrust-import-c %S/Inputs/std-print-invalid/stream.cpp 2>&1 | FileCheck %S/Inputs/std-print-invalid/checks.txt --check-prefix=STREAM

// FR-292: the std::print / std::println located-rejection ledger. Each
// case is a replacement field whose printf twin is NOT byte-identical to
// std::format for that argument type, or a form the printf machinery has no
// spelling for; each must be refused at the format string (or, for a
// reordering arg-id over a side-effecting argument, at that argument), never
// silently lowered. The accepted rows are byte-diffed in
// test/EndToEnd/cpp23-std-print.cpp. One input per case under
// Inputs/std-print-invalid/, the expected diagnostics in its checks.txt.
