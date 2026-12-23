// REQUIRES: cargo
// FR-229 Wave 1, capability B: the PADDING-FREE AGGREGATE byte view. The
// bytes are scattered per field at the field's C byte offset, in C
// declaration order, which is why Rust's own struct layout is irrelevant
// here and why this is sound where a `transmute` is not: nothing in the
// emitted crate depends on rustc laying `house_t` out the way clang did.
//
// The invariant pinned here is the OFFSET MAP. A `{int; int; double;}` on
// x86-64 is offsets 0/4/8 with size 16 and NO padding, so its object
// representation is fully determinate; getting a single field offset wrong
// (or emitting the fields in Rust's layout order rather than C's) produces
// a byte string that differs from the native's while still building
// cleanly, so `cargo build` cannot see it and only this diff can.
//
// EVERY struct viewed here is padding-free by clang's own `abi_layout`
// numbers (`size == sum(field sizes)` with contiguous offsets). Padded
// aggregates are a LOCATED rejection, not a test case, and deliberately so:
// C leaves padding bytes indeterminate, and the same clang -O0 binary
// prints `0100000007000000` for a `{char; int;}` on a clean stack and
// `01dddddd07000000` after the frame is dirtied. That is the byte-diff
// oracle's uninitialized-memory blind spot (FR-212), so admitting a padded
// aggregate would be unsound in a way this file could never detect --
// see byte-view-invalid.c for the pin that keeps it out.
//
// Seeds derive from `argc`; every field of every viewed object is assigned
// before the view is taken, and the callee only reads. Deterministic, no UB.
// Each viewed object is built field by field in a make_* function and
// returned BY VALUE, so the view is always of a whole struct value; a
// static analyzer that cannot see the bytes of an individually assigned
// int field then has no indeterminate read to report either.
//
// The subject is print_hex's MUTABLE byte view (`&mut [u8]`) beside print_hex_const's shared one. Static analysis asks for that
// parameter to point to const (c:S995), so this file is the program's
// Sonar-clean TWIN, where it does, and emitrust-ast-probe's `mutable-print-hex`
// mutation drops the pointee's const in the parsed clang AST (the
// declaration, every use, the function type, and the qualification
// conversion Sema put on each caller's argument). The changed unit goes
// through emitrust-cc's own import, lowering, actor lift and crate
// rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang's
// build of the changed unit printed back as C, whose argc == 1 stdout is
// also recorded in Inputs/byte-view-aggregate.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows the changed unit is the
// tree clang builds from its C; ORIGINAL pins the changed signature.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust mutable-print-hex %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check mutable-print-hex %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c mutable-print-hex %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: static void print_hex(unsigned char *p, int len) {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name byte_view_aggregate mutable-print-hex %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c mutable-print-hex %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/byte_view_aggregate > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/byte-view-aggregate.expected %t.native.out

int printf(const char *, ...);

typedef struct {
  int floors;
  int bedrooms;
  double bathrooms;
} house_t;

/* 4 + 4 == 8 == sizeof: padding-free. */
typedef struct {
  int a;
  int b;
} pair_t;

/* 8 + 8 == 16 == sizeof: padding-free even though the alignment is 8. */
typedef struct {
  double x;
  double y;
} point_t;

/* 1 + 1 + 2 == 4 == sizeof: padding-free with mixed widths. */
typedef struct {
  unsigned char lo;
  unsigned char hi;
  unsigned short both;
} packed_t;

static void print_hex(const unsigned char *p, int len) {
  for (int i = 0; i < len; i++)
    printf("%02x", p[i]);
  printf("\n");
}

static void print_hex_const(const unsigned char *p, int len) {
  for (int i = 0; i < len; i++)
    printf("[%02x]", p[i]);
  printf("\n");
}

static house_t make_house(int floors) {
  house_t house = {0};
  house.floors = floors;
  house.bedrooms = 3;
  house.bathrooms = 2.;
  return house;
}

static pair_t make_pair(int a, int b) {
  pair_t pair;
  pair.a = a;
  pair.b = b;
  return pair;
}

static point_t make_point(double x, double y) {
  point_t point;
  point.x = x;
  point.y = y;
  return point;
}

static packed_t make_packed(unsigned char lo, unsigned char hi,
                            unsigned short both) {
  packed_t packed;
  packed.lo = lo;
  packed.hi = hi;
  packed.both = both;
  return packed;
}

// The corpus 036 shape: the struct is filled field by field (make_house)
// and its bytes are viewed in the caller, through the mutable view and the
// shared one. (The shared view reads the house, not main's pair: a static
// analyzer reads a byte of pair's individually assigned int as
// uninitialized, c:S836, once print_hex's view is const in the twin.)
static void driver(int floors) {
  house_t house = make_house(floors);
  print_hex((unsigned char *)&house, sizeof(house));
  print_hex_const((const unsigned char *)&house, sizeof(house));
}

int main(int argc, char **argv) {
  pair_t pair;
  point_t point;
  packed_t packed;

  driver(argc);
  driver(-argc);

  pair = make_pair(0x11223344 + argc, -argc);
  print_hex((unsigned char *)&pair, sizeof(pair));

  point = make_point(0.5 * (double)argc, -1024.25 * (double)argc);
  print_hex((unsigned char *)&point, sizeof(point));

  packed = make_packed((unsigned char)(0xa0 + argc),
                       (unsigned char)(0x0b + argc),
                       (unsigned short)(0xc0de + argc));
  print_hex((unsigned char *)&packed, sizeof(packed));

  // The view must see the CURRENT field values, not the ones at declaration.
  pair.a = pair.a + 1;
  print_hex((unsigned char *)&pair, sizeof(pair));
  return 0;
}
