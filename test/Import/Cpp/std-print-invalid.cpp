// RUN: split-file %s %t
// RUN: not emitrust-import-c %t/shortest-float.cpp 2>&1 | FileCheck %s --check-prefix=SHORTEST
// RUN: not emitrust-import-c %t/signed-hex.cpp 2>&1 | FileCheck %s --check-prefix=SIGNEDHEX
// RUN: not emitrust-import-c %t/hash-hex.cpp 2>&1 | FileCheck %s --check-prefix=HASHHEX
// RUN: not emitrust-import-c %t/alt-bare-prec.cpp 2>&1 | FileCheck %s --check-prefix=ALTPREC
// RUN: not emitrust-import-c %t/centre.cpp 2>&1 | FileCheck %s --check-prefix=CENTRE
// RUN: not emitrust-import-c %t/fill.cpp 2>&1 | FileCheck %s --check-prefix=FILL
// RUN: not emitrust-import-c %t/dyn-width.cpp 2>&1 | FileCheck %s --check-prefix=DYNWIDTH
// RUN: not emitrust-import-c %t/bool.cpp 2>&1 | FileCheck %s --check-prefix=BOOL
// RUN: not emitrust-import-c %t/char-c-int.cpp 2>&1 | FileCheck %s --check-prefix=CHARC
// RUN: not emitrust-import-c %t/unsigned-sign.cpp 2>&1 | FileCheck %s --check-prefix=USIGN
// RUN: not emitrust-import-c %t/long-double.cpp 2>&1 | FileCheck %s --check-prefix=LDOUBLE
// RUN: not emitrust-import-c %t/locale.cpp 2>&1 | FileCheck %s --check-prefix=LOCALE
// RUN: not emitrust-import-c %t/binary.cpp 2>&1 | FileCheck %s --check-prefix=BINARY
// RUN: not emitrust-import-c %t/reorder-effect.cpp 2>&1 | FileCheck %s --check-prefix=REORDER
// RUN: not emitrust-import-c %t/stream.cpp 2>&1 | FileCheck %s --check-prefix=STREAM

// FR-292: the std::print / std::println located-rejection ledger. Each
// case is a replacement field whose printf twin is NOT byte-identical to
// std::format for that argument type, or a form the printf machinery has no
// spelling for; each must be refused at the format string (or, for a
// reordering arg-id over a side-effecting argument, at that argument), never
// silently lowered. The accepted rows are byte-diffed in
// test/EndToEnd/cpp23-std-print.cpp.

//--- shortest-float.cpp
#include <print>

int main() {
  double d = 1.5;
  // SHORTEST: shortest-float.cpp:6:16: error: unsupported: std::println: std::format shortest round-trip floating-point form (give a presentation type such as 'f' or 'g', or a precision)
  std::println("{}", d);
  return 0;
}

//--- signed-hex.cpp
#include <print>

int main() {
  int i = -1;
  // SIGNEDHEX: signed-hex.cpp:6:16: error: unsupported: std::println: std::format radix form of a signed integer (std::format prints a negative value as sign and magnitude; cast to the unsigned type to print the bit pattern)
  std::println("{:x}", i);
  return 0;
}

//--- hash-hex.cpp
#include <print>

int main() {
  unsigned u = 0;
  // HASHHEX: hash-hex.cpp:6:16: error: unsupported: std::println: std::format '#' on a hexadecimal field (std::format writes the 0x prefix for zero too)
  std::println("{:#x}", u);
  return 0;
}

//--- alt-bare-prec.cpp
#include <print>

int main() {
  double d = 19.0;
  // ALTPREC: alt-bare-prec.cpp:6:16: error: unsupported: std::println: std::format '#' with a precision and no presentation type (write the 'g' type)
  std::println("{:#.3}", d);
  return 0;
}

//--- centre.cpp
#include <print>

int main() {
  int i = 1;
  // CENTRE: centre.cpp:6:16: error: unsupported: std::println: std::format centre alignment '^'
  std::println("{:^5}", i);
  return 0;
}

//--- fill.cpp
#include <print>

int main() {
  int i = 1;
  // FILL: fill.cpp:6:16: error: unsupported: std::println: std::format fill character other than a space
  std::println("{:*>5}", i);
  return 0;
}

//--- dyn-width.cpp
#include <print>

int main() {
  int i = 1;
  // DYNWIDTH: dyn-width.cpp:6:16: error: unsupported: std::println: std::format width taken from an argument
  std::println("{:{}}", i, 5);
  return 0;
}

//--- bool.cpp
#include <print>

int main() {
  bool b = true;
  // BOOL: bool.cpp:6:16: error: unsupported: std::println: std::format argument of a type outside the supported set (integers, char, float, double, C strings)
  std::println("{}", b);
  return 0;
}

//--- char-c-int.cpp
#include <print>

int main() {
  int i = 65;
  // CHARC: char-c-int.cpp:6:16: error: unsupported: std::println: std::format 'c' on an integer argument (cast it to char)
  std::println("{:c}", i);
  return 0;
}

//--- unsigned-sign.cpp
#include <print>

int main() {
  unsigned u = 1;
  // USIGN: unsigned-sign.cpp:6:16: error: unsupported: std::println: std::format sign option on an unsigned integer
  std::println("{:+}", u);
  return 0;
}

//--- long-double.cpp
#include <print>

int main() {
  long double ld = 1.5L;
  // LDOUBLE: long-double.cpp:6:16: error: unsupported: std::println: std::format argument of a type outside the supported set (integers, char, float, double, C strings)
  std::println("{:f}", ld);
  return 0;
}

//--- locale.cpp
#include <print>

int main() {
  int i = 1;
  // LOCALE: locale.cpp:6:16: error: unsupported: std::println: std::format locale-specific form 'L'
  std::println("{:L}", i);
  return 0;
}

//--- binary.cpp
#include <print>

int main() {
  unsigned u = 5;
  // BINARY: binary.cpp:6:14: error: unsupported: std::print: std::format presentation type 'b'
  std::print("{:b}", u);
  return 0;
}

//--- reorder-effect.cpp
#include <print>

int main() {
  int i = 1;
  // REORDER: reorder-effect.cpp:6:30: error: unsupported: std::println argument with side effects under a std::format string that reorders, repeats or skips its arguments
  std::println("{1} {0}", i, ++i);
  return 0;
}

//--- stream.cpp
#include <cstdio>
#include <print>

void f(FILE *out) {
  // STREAM: stream.cpp:6:16: error: unsupported: std::println to a FILE* stream other than the literal stdout or stderr
  std::println(out, "{}", 1);
}
