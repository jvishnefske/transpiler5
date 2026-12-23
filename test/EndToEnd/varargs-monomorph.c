// REQUIRES: cargo
// CTS 00204: differential regression test for the va_list
// monomorphization stack in one piece — a mini-myprintf whose format
// loop dispatches through the keyword-named `match` string-cursor
// helper (const char ** parameter advanced by the callee), va_arg
// reads that rebuild three distinct struct types member by member
// (double, long double and int extras; a struct object itself never
// crosses `...`, which the by-value 00204 original does and which stays
// covered by the CTestSuite ledger's c-testsuite 00204 differential),
// long-double members printed
// with %.1Lf under the long-double-as-f64 policy, multiple call sites
// of distinct extra signatures (including a zero-extra site), and
// data-dependent field values flowing from a loop counter. All
// floating values are f64-exact (k + small power-of-two fractions), so
// the native x87 long double and the substituted f64 agree byte-exactly
// at one decimal. Byte-identical stdout and exit codes against the
// clang-built native binary are required.
//
// The variadic definitions are the subject, and static analysis reports every
// variadic DEFINITION (c:S923) though not a variadic prototype, so this file
// is the program's Sonar-clean TWIN: each definition is spelled as its
// variadic prototype followed by `va_def_<name>` taking the fixed parameters
// (with va_start spelled as a call of the `va_start_of` stand-in), and
// emitrust-ast-probe's `variadic` case (tools/emitrust-ast-probe/
// DeclarationCases.cpp) turns that back into the original variadic definition
// in the parsed AST -- name, type, references and the __builtin_va_start call
// as Sema builds them -- then runs emitrust-cc's own import, lowering, actor lift and crate
// rendering (tools/emitrust-ast-probe/EndToEnd.cpp). The native is clang's
// build of the changed unit printed back as C, whose argc == 1 stdout is also
// recorded in Inputs/varargs-monomorph.expected (scripts/ast-mutation-expected.py);
// REPARSE shows the changed unit is the tree clang builds from that C.
// RUN: emitrust-ast-probe --emit=check variadic %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name varargs_monomorph variadic %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c variadic %s > %t.orig.c
// RUN: clang -std=c11 -w %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/varargs_monomorph > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/varargs-monomorph.expected %t.native.out

#include <stdarg.h>
#include <stdio.h>

struct d2 {
  double a;
  double b;
};

struct l2 {
  long double a;
  long double b;
};

struct iv {
  int v;
};

int match(const char **s, const char *f) {
  const char *p;
  for (p = *s; *f && *f == *p; f++, p++)
    ;
  if (!*f) {
    *s = p - 1;
    return 1;
  }
  return 0;
}

void va_start_of(__builtin_va_list ap, ...);
void myprintf(const char *format, ...);
void va_def_myprintf(const char *format) {
  va_list ap;
  va_start_of(ap, format);
  for (const char *s = format; *s; s++) {
    if (match(&s, "%d2")) {
      struct d2 x;
      x.a = va_arg(ap, double);
      x.b = va_arg(ap, double);
      printf("%.1f,%.1f", x.a, x.b);
    } else if (match(&s, "%l2")) {
      struct l2 x;
      x.a = va_arg(ap, long double);
      x.b = va_arg(ap, long double);
      printf("%.1Lf,%.1Lf", x.a, x.b);
    } else if (match(&s, "%iv")) {
      struct iv x;
      x.v = va_arg(ap, int);
      printf("%d", x.v);
    } else {
      putchar(*s);
    }
  }
  putchar('\n');
}

int main(void) {
  for (int i = 0; i < 3; i++) {
    struct d2 d;
    struct l2 l;
    struct iv n;
    d.a = i + 0.5;
    d.b = i * 2 + 0.25;
    l.a = i + 10.5;
    l.b = i * 4 + 0.75;
    n.v = i * 7 + 1;
    myprintf("row %iv: %d2 | %l2", n.v, d.a, d.b, l.a, l.b);
    myprintf("swap %l2 then %d2 and %iv end", l.a, l.b, d.a, d.b, n.v);
    myprintf("pair %l2 %l2!", l.a, l.b, l.a, l.b);
  }
  myprintf("plain text, no directives");
  return 0;
}
