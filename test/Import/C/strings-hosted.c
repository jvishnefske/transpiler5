// C99-48 / CTS-L1: hosted <string.h> subset over the C99-28 string model.
// Definition-less calls lower by name to one-per-module safe Rust helpers
// over i8 slices: the destination/source regions (char arrays, string
// literal backings, or pointers into either) are borrowed as
// `emitrust.slice_of` byte slices from their cursors, so every helper
// access is a bounds-checked slice index — no unsafe anywhere. strchr and
// strrchr return a found index (or -1 for C's NULL), consumed by the
// printf %s interception and by null-pointer comparisons.
// RUN: emitrust-import-c %s | FileCheck %S/Inputs/strings-hosted.c.checks

#include <stdio.h>
#include <string.h>

int main(void) {
  char a[10];

  // strcpy of a literal into a char array: mutable destination slice at
  // cursor 0, shared borrow of the literal's read-only backing.
  strcpy(a, "hello");

  // The copied-into array reads back through the %s machinery. FR-191: a
  // width-less %s over a char region writes its RAW BYTES, so the Latin-1
  // __emitrust_cstr Display funnel (two UTF-8 bytes for every byte >= 0x80)
  // is gone from every %s here; the whole format was consumed, so the
  // trailing newline folds into a bare `println!()`.
  printf("%s\n", a);

  // strncpy carries its count as i64.
  strncpy(a, "gosh", 2);

  // strcat finds the destination NUL inside the helper.
  strcat(a, "!");

  // Comparisons are value-position calls returning C's int.
  int cmp = strcmp(a, "apple") + strncmp(a, "go", 2);

  // strlen now accepts a char array (not only literal-bound pointers);
  // the u64 result narrows per the call's declared size_t type.
  int len = (int)strlen(a);

  // strchr feeding %s: the helper's relative index offsets the argument's
  // cursor and the region is re-sliced there for __emitrust_cstr_out.
  printf("%s\n", strchr(a, 'o'));

  // strrchr against NULL folds to an index test against -1.
  printf("%d\n", strrchr(a, 'x') == NULL);

  // %s of a pointer to an array element slices from that element.
  printf("%s\n", &a[1]);

  // memset through a void* parameter strips the implicit bitcast and
  // borrows the destination mutably from &a[1]'s cursor.
  memset(&a[1], 'r', 4);

  // memcpy with both arguments in the same array would alias a mutable
  // borrow, so the array is borrowed mutably once and the helper receives
  // both cursors (copy_within).
  memcpy(&a[2], a, 2);

  // memcpy between distinct regions borrows two slices.
  char b[10];
  memcpy(b, a, 4);

  // memcmp compares byte runs with an i64 count.
  int mem = memcmp(a, "grgr", 4);

  return cmp + len + mem;
}

// Each requested helper is emitted exactly once, as safe Rust.
