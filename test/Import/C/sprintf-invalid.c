// RUN: split-file %s %t
// RUN: not emitrust-import-c %t/nonliteral.c 2>&1 | FileCheck %s --check-prefix=NONLITERAL
// RUN: not emitrust-import-c %t/precision.c 2>&1 | FileCheck %s --check-prefix=PRECISION
// RUN: not emitrust-import-c %t/literal-dest.c 2>&1 | FileCheck %s --check-prefix=LITDEST

// CTS-P9 boundaries: sprintf-family shapes outside the literal-format subset
// keep located rejections. sprintf and snprintf share one lowering
// (`emitSprintf`), so each boundary is pinned through the bounded
// `snprintf` spelling, which keeps the input a defined program (no
// unbounded buffer write); the shared checks fire identically for both.

// The format must be an ordinary string literal, exactly like printf's: a
// const pointer initialized from one (whose contents the compiler can still
// check) is not.
//--- nonliteral.c
int snprintf(char *s, unsigned long n, const char *fmt, ...);
int main(void) {
  char buf[8];
  const char *const fmt = "%d";
  snprintf(buf, sizeof buf, fmt, 1);
  return 0;
}
// NONLITERAL: nonliteral.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: snprintf format must be an ordinary string literal

// A '*' precision stays outside the shared C99-47 directive grammar, so
// the shared translator keeps its located rejection for snprintf too.
//--- precision.c
int snprintf(char *s, unsigned long n, const char *fmt, ...);
int main(void) {
  char buf[8];
  snprintf(buf, sizeof buf, "%.*d", 3, 5);
  return 0;
}
// PRECISION: precision.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: '*' precision in printf format

// A string-literal-backed region is read-only and cannot be the snprintf
// destination (same policy as the <string.h> copy helpers).
//--- literal-dest.c
int snprintf(char *s, unsigned long n, const char *fmt, ...);
int main(void) {
  char *p = "abcdef";
  snprintf(p, 7, "%d", 1);
  return 0;
}
// LITDEST: literal-dest.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: a string literal region cannot be a mutable string argument
