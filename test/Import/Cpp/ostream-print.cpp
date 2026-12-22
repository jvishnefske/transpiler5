// RUN: emitrust-import-c %s | FileCheck %S/Inputs/ostream-print.checks
// W2.22: a statement-position `std::cout` / `std::cerr` `<<` chain lowers
// to the Rust print macros. Pins the four decisions the byte-diff oracle
// depends on, at the IR level, so a later "cleanup" cannot quietly move
// them:
//
//  1. FUSION. A chain is fused into ONE `println!`/`print!` with a
//     multi-slot format string, not one macro call per operand. String
//     literals fold into the format text (`{`/`}` doubled), so
//     `cout << "i=" << i << std::endl` is a single `println!("i={}", i)`.
//     `std::endl` contributes only a newline byte, which `emitPrintMacro`
//     folds into the `println!` spelling.
//
//  2. SEGMENTATION, which is what keeps fusion CORRECT. C++17 sequences
//     `E1 << E2` left to right and writes E1's output BEFORE E2 is
//     evaluated; hoisting every operand into a `let` ahead of one macro
//     call reorders output whenever an operand's side effect writes to a
//     stream (measured: `<X1>a2b` where C++ prints `a<X1>2b`). So the
//     pending segment is FLUSHED before a side-effecting operand is
//     evaluated. A `char` operand flushes for the same reason -- it is a
//     raw byte write, not a format hole.
//
//  3. THE FORMATTING FUNNELS, each chosen against a measured libstdc++
//     divergence: `double`/`float` through `__emitrust_fmt_float(.., 2, -1,
//     0, 0)` (libstdc++ `operator<<(double)` is `%g` with 6 significant
//     digits, where Rust's `{}` prints `0.3333333333333333` and `1000000`);
//     `bool` zero-extended to i32 (C++ prints `1`/`0`, Rust's `{}` prints
//     `true`/`false`); `char`/`signed char`/`unsigned char` through
//     `__emitrust_byte_out` (all three are CHARACTER overloads writing ONE
//     raw byte, where the `__emitrust_fmt_c` Display funnel emits two-byte
//     UTF-8 for 128..=255); every integer through a cast to the RESOLVED
//     overload's exact width and signedness.
//
//  4. `std::cerr` selects the stderr twins `eprint!`/`eprintln!` and
//     `__emitrust_byte_err` -- no new dialect op, `emitrust.call_opaque`
//     already renders any callee verbatim.
//
// The byte-for-byte oracle for all of it is test/EndToEnd/cpp-iostream.cpp
// and the Cpp17Suite corpus entry 01005.cpp; this file pins the SHAPE so a
// regression names itself here first. See test/Import/Cpp/ostream-invalid.cpp
// for everything that stays a located rejection.
#include <iostream>
#include <string>
#include <print>

static int trace(bool push, int k) {
  static int digits = 0;
  if (push)
    digits = digits * 10 + k;
  return digits;
}
int bump(int k) {
  int now = trace(true, k);
  std::print("<b{}>", k);
  return now;
}

void literal_only(void) {
  // A chain of literals only: the whole text folds into the format string,
  // braces doubled, and the trailing endl picks `println!`.
  std::cout << "a{" << "}b" << std::endl;
}

void bare_endl(void) {
  // The whole format is one newline with no holes: rendered from an empty
  // args array so the emitter spells `println!()`, never `println!("")`.
  std::cout << std::endl;
}

void no_newline_tail(int i) {
  // No endl anywhere: `print!`, with no trailing newline invented.
  std::cout << "tail:" << i;
}

void integers(short sh, unsigned short ush, int i, unsigned u, long l,
              unsigned long ul) {
  // Each operand is cast to the RESOLVED overload's width and signedness
  // (this is why an unscoped enum or a size_t prints what C++ prints, not
  // what the written type suggests), then printed with a plain `{}` -- Rust
  // and libstdc++ agree byte for byte on every integer width, at the
  // extremes included.
  std::cout << sh << " " << ush << " " << i << " " << u << " " << l << " "
            << ul << std::endl;
}

void booleans(int i) {
  bool flag = i > 0;
  // C++ prints 1/0 in the default (non-boolalpha) stream state; the
  // zero-extension to i32 is what makes Rust's `{}` agree.
  std::cout << flag << std::endl;
}

void floats(double d, float f) {
  // Both overloads are %g/6-significant-digits by construction in
  // libstdc++, which the project's C-compatible helper reproduces exactly
  // (conv=2 is 'g', prec=-1 is C's default 6). The float widens to f64
  // first, exactly as `operator<<(float)` hands its argument to
  // `_M_insert<double>`.
  std::cout << d << " " << f << std::endl;
}

void chars(char c, signed char sc, unsigned char uc) {
  // All three are CHARACTER overloads in libstdc++ (measured: `(signed
  // char)-5` and `(unsigned char)200` each write ONE raw byte, not a
  // number). A raw write is not a format hole, so the pending segment
  // flushes around each one, in program order, on the same buffered
  // stdout handle `print!` locks.
  std::cout << "c=" << c << " sc=" << sc << " uc=" << uc << std::endl;
}

void strings(void) {
  std::string s = "ab";
  // A std::string operand borrows its String place shared and prints by
  // Display -- the same lowering, on the same place, that
  // `printf("%s", s.c_str())` already uses.
  std::cout << "s=" << s << std::endl;
}

void side_effecting_operands(void) {
  // THE sequencing pin. `bump()` writes to stdout itself, so the pending
  // segment MUST be flushed before each call: the emitted order is
  // print!("seq:") / bump(1) / print!("{},") / bump(2) / ... Fusing the
  // three calls ahead of one macro would print `<b1><b2><b3>1,12,123`
  // where C++ prints `<b1>1,<b2>12,<b3>123`.
  std::cout << "seq:" << bump(1) << "," << bump(2) << "," << bump(3)
            << std::endl;
}

void errors(int i, char c) {
  // std::cerr selects the stderr twins throughout -- the macro AND the raw
  // byte funnel. `emitrust.call_opaque` renders any callee verbatim, so no
  // dialect op or emitter change is involved.
  std::cerr << "err " << i << std::endl;
  std::cerr << "b=" << c << std::endl;
}
