// RUN: emitrust-import-c %s | FileCheck %S/Inputs/strings-exprs.c.checks

// C99-28 completion: string literals beyond the initializer and printf
// positions — expression-position element reads, sizeof, adjacent-literal
// concatenation, the full simple/octal/hex escape set, and unsigned char
// element types. The ASCII-only policy on literal bytes is unchanged
// (see strings-invalid.c).

// A file-scope unsigned char array takes a string initializer exactly like
// a plain char array; the elements are the unsigned ui8 domain.
unsigned char ug[] = "hi";

// Adjacent string literals concatenate in translation phase 6 (clang folds
// them into one StringLiteral before import); the array fills with the
// joined bytes plus the NUL, remaining elements keeping the zero fill. The
// first piece comes from a macro, the usual reason to write adjacent
// literals at all.
#define CAT_HEAD "ab"
int concat(void) {
  char cat[6] = CAT_HEAD "cd";
  return cat[3];
}

// A block-scope unsigned char array initializer assigns ui8 constants
// through the emitrust.constant unsigned domain (bytes are bytes; the
// ASCII policy keeps every value in 0..=127 for both element types).
int ubytes(void) {
  unsigned char u[4] = "ab";
  return u[0];
}

// The full C escape set arrives from clang already decoded to bytes; the
// per-byte machinery is spelling-blind, so \a \b \f \v \r \? and the
// octal/hex forms land as their byte values (7 8 12 11 13 63 65 65).
int escapes(void) {
  char e[9] = "\a\b\f\v\r\?\x41\101";
  return e[0];
}

// sizeof of a string literal is the array size — length plus the
// terminating NUL (C99 6.5.3.4), folded through clang's layout query.
long size_of(void) {
  return sizeof("abc");
}

// A subscript directly on a literal reads through the same cached
// read-only const backing a bound pointer would use; the backing holds
// the bytes plus the NUL.
int subscript(int i) {
  return "abc"[i];
}

// The deref-of-arithmetic spelling decays the literal to (backing,
// cursor 0) on demand and reads the byte at the offset, exactly like a
// walking pointer bound to the literal (CTS-P1).
int deref(void) {
  return *("qr" + 1);
}
