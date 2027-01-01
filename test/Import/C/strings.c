// RUN: emitrust-import-c %s | FileCheck %S/Inputs/strings.c.checks --implicit-check-not='"__emitrust_cstr"' --implicit-check-not='"__emitrust_fmt_c"'

int printf(const char *fmt, ...);
int puts(const char *s);
int putchar(int c);

// A file-scope `char s[] = "..."` folds to a typed i8 element list through
// the constant-evaluator path, including the implicit terminating NUL.
char greeting[] = "hi";

int main(void) {
  // A block-scope `char s[N] = "..."` assigns the literal's bytes plus the
  // terminating NUL element by element (C99 6.7.8p14); elements past the
  // literal keep the place's default zero value.
  char buf[4] = "ab";

  // A %s string literal argument becomes an `emitrust.literal` holding a
  // `&'static str`, consumed by an ordinary `{}` placeholder.
  printf("%s says %s\n", "she", "hi");

  // A %s char-array lvalue is borrowed whole and written by the on-demand
  // __emitrust_cstr_out helper, which stops at the first NUL like C.
  // FR-191: the Latin-1 __emitrust_cstr Display funnel this replaced mapped
  // each byte to a Rust `char`, emitting TWO UTF-8 bytes for every byte
  // >= 0x80 where C writes one (measured miscompile). A raw write is not a
  // format hole, so the trailing newline is a bare `println!()`.
  printf("%s\n", buf);

  // A global char array stages the usual whole-value local copy first.
  printf("%s\n", greeting);

  // Definition-less puts lowers through the same %s machinery (both literal
  // and char-array shapes); braces and quotes are escaped for the Rust
  // literal spelling. FR-191: puts is the same stdout position as
  // `printf("%s\n", ...)`, so a char-array argument writes raw bytes and the
  // bare `println!()` supplies puts' newline.
  puts("brace {x} quote \"q\"");
  puts(buf);

  // FR-194: definition-less putchar writes the argument truncated to ONE
  // BYTE through __emitrust_byte_out. C writes `(unsigned char)c` -- that one
  // character (C11 7.21.7.9) -- for every value 0..255; the __emitrust_fmt_c
  // Display funnel this replaced widened the byte to a Unicode scalar and
  // `Display for char` writes UTF-8, so a byte >= 0x80 came out as two and a
  // getchar/putchar cat loop silently doubled the length of any binary input
  // (measured: native `c8 ff`, emitted `c3 88 c3 bf`). There is no format
  // hole and no second argument, so no print! is emitted at all.
  putchar('A');
  return 0;
}

// Both raw-bytes helpers are emitted once at module level, and both write on
// the same globally buffered stdout handle print! locks; __emitrust_cstr_out
// honors C's stop-at-first-NUL semantics by scanning for the terminator. The
// two Display funnels they replaced (__emitrust_cstr, __emitrust_fmt_c) are
// no longer requested at all -- an unused helper is an `unused` deny in the
// emitted crate -- which the whole-output --implicit-check-not on the RUN
// line pins for both.
// FR-228 routed the raw byte through the crate-wide stdout writer:
// sharing `print!`'s LOCK was never enough once the two had to share
// its BUFFERING MODEL as well.
