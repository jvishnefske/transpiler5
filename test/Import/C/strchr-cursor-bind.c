// FR-230's frontier C+E: a `strchr`/`strrchr` result BOUND to a pointer, and
// a pointer assignment used as an rvalue. Before this, the only admitted
// consumptions of a search result were a printf `%s` argument and a null
// comparison, so the ordinary C idiom
//
//     for (const char *s = in; s = strchr(s, c); s++) ...
//
// was refused twice over: once by the pointer-region analysis (the call was
// not an address expression) and once by the pointer-expression evaluator
// (an assignment has no pointer decomposition).
//
// WHY THIS IS NOT A NEW MODEL. `__emitrust_strchr(s: &[i8], c: i32) -> i64`
// already answered index-or-`-1` into argument 0's own region, which is
// EXACTLY FR-104's param-cursor return with the plan supplied by the library
// instead of proven from a body. So the search reuses that arm's shape: the
// same region, cursor advanced by the index, and the CTS-P8 non-null flag is
// `index != -1`. Nothing new reaches the dialect.
//
// PIN FIRMNESS:
//   FIRM  - the search lowers to ONE `__emitrust_strchr` call whose i64
//           result is compared against -1 to produce the non-null flag, and
//           whose payload is CLAMPED by that flag before it offsets the
//           argument's cursor (a raw -1 would index backwards);
//   FIRM  - the assignment-as-rvalue STORES BEFORE IT READS: the flag cell
//           and the cursor cell are written, then reloaded, so the condition
//           tests the new binding and not the old one;
//   FIRM  - `strrchr` is the same shape through `__emitrust_strrchr`;
//   FIRM  - a dereference of the possibly-null result carries the CTS-P8
//           guard -- C says the not-found deref is undefined, and a panic is
//           the loud direction;
//   LOOSE - SSA numbering, block structure and the emitted Rust text.
// RUN: emitrust-ast-probe assign-in-condition %s | FileCheck %S/Inputs/strchr-cursor-bind.c.checks
// RUN: emitrust-ast-probe --shape assign-in-condition %s | FileCheck %S/Inputs/strchr-cursor-bind.c.checks --check-prefix=ASSIGN
//
// Static analysis reports an assignment used as a condition in every
// spelling, so count_for below writes the condition as the bare call and
// emitrust-ast-probe's `assign-in-condition` case makes it
// `s = strchr(s, c)` exactly as clang builds corpus 028's line (ASSIGN);
// the CHECK lines run on that module.

#include <string.h>

// The corpus 028 loop (its assignment from the probe, see above): the
// assignment IS the condition.
int count_for(const char *in, char c) {
  int res = 0;
  for (const char *s = in; strchr(s, c); s++)
    res++;
  return res;
}
// The store-then-read-back that makes the assignment an rvalue.

// A plain single bind with an explicit null test: no assignment-as-rvalue
// at all, just the region source.
int bind_once(const char *in, char c) {
  const char *s = strchr(in, c);
  if (s == 0)
    return -1;
  return (int)*s;
}

// The walking re-assignment as a STATEMENT, which needs only the region
// source; the null test is separate.
int count_stmt(const char *in, char c) {
  const char *s = in;
  int res = 0;
  for (;;) {
    s = strchr(s, c);
    if (s == NULL)
      break;
    res++;
    s++;
  }
  return res;
}

// `strrchr` is the same decomposition over the reverse helper.
int last_byte(const char *in, char c) {
  const char *s = in;
  if ((s = strrchr(s, c)))
    return (int)*s;
  return -1;
}

// A dereference with NO null test in the C: the search may return NULL, the
// C deref is then undefined, and the CTS-P8 guard makes it loud instead of
// reading the region's first byte.
int unguarded(const char *in, char c) {
  const char *s = strchr(in, c);
  return (int)*s;
}
