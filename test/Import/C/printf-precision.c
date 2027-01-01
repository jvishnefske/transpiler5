// RUN: emitrust-import-c %s | FileCheck %S/Inputs/printf-precision.c.checks --implicit-check-not='"__emitrust_cstr_n"' --implicit-check-not='"__emitrust_fmt_c"'

// C99-47: integer precision, the '+'/' '/'#' flags, the h/hh/ll length
// modifiers, %s precision/width, and %c width.

int printf(const char *fmt, ...);

int main(void) {
  int d = -42;
  unsigned int u = 255u;
  long long ll = 5;
  char buf[8] = "abcdef";

  // Integer precision and sign flags route through the on-demand
  // __emitrust_fmt_i64 helper (value sign-extended to i64; precision,
  // width, and the flag bitmask travel as i32 constants).
  printf("%.5d %+d % d %+10.5d\n", d, d, d, d);

  // Unsigned precision and '#' route through __emitrust_fmt_u64 (value
  // zero-extended to ui64, with the base as the second argument).
  printf("%#x %#o %.5u %#8.5X\n", u, u, u, u);

  // h/hh reduce the int-promoted argument to short/char range with the
  // same `as`-casts as the width-mismatch rule, then use the 1:1 Rust
  // format-spec fast path.
  printf("%hd %hhd\n", d, d);
  printf("%hu %04hhx\n", d, d);

  // ll is 64-bit, identical to l on this target.
  printf("%lld %llx\n", ll, ll);

  // %.Ns of a string literal truncates at import time.
  printf("%.3s\n", "abcdef");

  // %.Ns of a char array routes through the raw-bytes __emitrust_cstr_n_out
  // (stops at N bytes or the first NUL, whichever comes first). FR-191: the
  // Display twin __emitrust_cstr_n mapped each byte to a Rust `char`, which
  // re-encoded every byte >= 0x80 as two UTF-8 bytes where C writes one; the
  // width-less %s/%.Ns holes over a char region therefore write raw bytes and
  // the surrounding format text flushes as its own macro call.
  printf("%.4s\n", buf);

  // Width on %s right-aligns by default (C's rule; Rust's string formatting
  // would left-align, so the alignment is explicit). FR-194: a WIDTH-BEARING
  // %c still writes its raw byte, because C pads the ONE byte to the field
  // with spaces and the width is a compile-time constant -- the padding is
  // literal text in the segments AROUND the raw write, so no formatter is
  // needed and no byte >= 0x80 ever reaches the UTF-8 `Display for char`.
  // That is the difference from %s, whose padding depends on a length only
  // the formatter knows at run time and which therefore keeps the funnel.
  printf("[%10s][%-10s][%5c][%-5c]\n", "x", "y", 65, 66);

  return 0;
}

// The helper family is emitted once at module level: the bounded-%s
// helper, then the shared integer core plus the signed and unsigned
// wrappers. Only the raw-bytes bounded helper is requested -- the Display
// twin is unreferenced and must not be emitted (an unused helper is an
// `unused` deny in the emitted crate).
