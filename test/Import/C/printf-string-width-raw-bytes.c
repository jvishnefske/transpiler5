// RUN: emitrust-import-c %s | FileCheck %S/Inputs/printf-string-width-raw-bytes.c.checks --implicit-check-not='"__emitrust_cstr"'

// FR-193 item 2: a `%s` directive carrying a FIELD WIDTH lowers to
// `__emitrust_cstr_pad_out` -- raw payload bytes plus raw space padding
// computed from the C BYTE length of the converted run -- instead of the
// Latin-1 `__emitrust_cstr` Display funnel, which re-encoded every byte
// >= 0x80 as TWO UTF-8 bytes. FR-191 excluded exactly this path, reasoning
// that "a raw `write_all` cannot pad", and recorded it as a scope note; it
// was a live miscompile. Measured on the pre-fix tool for
// `printf("A[%10s]\n", buf)` with buf = 81 8e 9b a8 7a:
//     native : 41 5b 20 20 20 20 20 81 8e 9b a8 7a 5d 0a
//     emitted: 41 5b 20 20 20 20 20 c2 81 c2 8e c2 9b c2 a8 7a 5d 0a
// The pad COUNT was already right (`__emitrust_cstr` yields one Rust `char`
// per C byte and Rust's `{:>10}` pads by char count); only the payload
// ENCODING diverged. The raw path therefore has to reproduce the same pad
// arithmetic, which is why the width, the precision and the '-' flag all
// travel as i32 constants -- '*' width/precision and the '0' flag are
// located rejections, so every one of them is known at import time and only
// the run length is a runtime quantity.
//
// The byte-level differential that actually proves the repair is
// test/EndToEnd/printf-string-width-nonascii.c; this file pins the LOWERING
// so a regression shows up as an IR shape change, not only as a diff of a
// built binary.
//
// The `--implicit-check-not` is load-bearing: every `%s` in this file must
// take the raw path, so the module must stop requesting `__emitrust_cstr`
// altogether (an unused helper is an `unused` deny in the emitted crate).
// It matches the QUOTED callee name, so it does not collide with the
// `__emitrust_cstr_pad_out`/`_out`/`_n_out` helper names.

#include <stdio.h>

char gwbuf[8];

void width_shapes(void) {
  char buf[8];
  buf[0] = (char)0xff;
  buf[1] = 'z';
  buf[2] = 0;

  // Right alignment (C's default) is flags == 0; the pending segment
  // flushes as its own `print!` first, exactly like the unpadded bypass.
  printf("[%10s]\n", buf);

  // The '-' flag is bit 1 of the same flag bitmask the `__emitrust_fmt_*`
  // helpers use. No other flag can reach here: '+'/' '/'#' are rejected on
  // `%s` by C99 7.19.6.1p6, and '0' is undefined there and rejected too.
  printf("[%-10s]\n", buf);

  // Width AND precision: a non-negative precision bounds the run, and the
  // pad is then computed from the TRUNCATED byte length. `-1` is the
  // "no precision" spelling, so the two parameters cannot be confused.
  printf("[%10.3s]\n", buf);

  printf("[%-10.3s]\n", buf);

  // Precision ZERO is a real value, not "absent": the run is empty and the
  // whole field is padding.
  printf("[%6.0s]\n", buf);

  // A mid-buffer `&buf[i]` and a staged global copy reach the padded raw
  // path through the same slice shapes the unpadded bypass admits.
  printf("[%4s]\n", &buf[1]);
  printf("[%4s]\n", gwbuf);

  // Format text on both sides plus a trailing `%d`: the padded raw write
  // lands BETWEEN the two segments, so the surrounding literal text keeps
  // its order relative to the payload.
  printf("pre[%6s]post %d\n", buf, 3);

  // An unpadded `%s` in the same module still takes the plain helper: the
  // padded form is an addition, not a replacement.
  printf("[%s]\n", buf);

  // The `%.Ns`-only form likewise keeps its own helper and its i64 count.
  printf("[%.2s]\n", buf);
}

void literal_keeps_formatter(void) {
  // A string LITERAL argument is a `&'static str`, never entered the byte
  // funnel, and is ASCII by import rule -- so a width on it stays a plain
  // Rust format placeholder. Nothing here requests `__emitrust_cstr`.
  printf("[%10s][%-10s][%10.3s]\n", "abc", "abc", "abcdef");
  // The precision on a literal is applied AT IMPORT -- the third operand is
  // the already-truncated `"abc"`, not `"abcdef"` under a `{:.3}` -- so the
  // placeholder carries the width alone.
}

