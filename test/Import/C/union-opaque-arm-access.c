// FR-83: an ARM ACCESS on an FR-78 opaque-union blob — u.<arm>.<field...>
// down to an INTEGER SCALAR leaf (including an array-ELEMENT leaf at a
// constant or runtime index), dot or arrow — lowers to a byte view of the
// blob at the leaf's clang-computed (ASTRecordLayout) offset: multi-byte
// leaves read via `T::from_ne_bytes` over the window's bytes and write via
// `T::to_ne_bytes` (the established CTS-P11 wide-byte image — per-byte
// gather into a fixed [u8; K], NO try_into/unwrap panic path), one-byte
// leaves are a single blob subscript. C's punning-through-arms falls out
// because every arm reads the same bytes: the blob IS the union's C
// memory. The IR op granularity for the byte view is GREEN's choice —
// these pins hold the blob projection (member["u"] -> member["opaque"],
// never an arm name), the ne_bytes spellings, the runtime-cursor scaling,
// and the staged-global traffic; the pun VALUES are pinned by byte-diff in
// test/EndToEnd/union-opaque-arm-pun.c. Everything NOT an integer-scalar
// leaf (whole-arm copies, array decay, float leaves, address-of an arm,
// arm initializers) stays a located rejection —
// union-opaque-aggregate-invalid.c pins that frontier, and the emitter
// backstop still refuses any unenumerated leak (errors.mlir).
// RUN: emitrust-import-c %s | FileCheck %S/Inputs/union-opaque-arm-access.c.checks

union U {
  struct { unsigned a[4]; unsigned char z; } ip6;
  struct { unsigned a; } ip4;
}; /* dual-stack shape: 20-byte blob; ip6.a[k] at 4k, ip6.z at 16, ip4.a at 0 */

struct Rec {
  int tag;
  union U u;
};

struct Rec g;


// Arrow read, const offset 0, 4-byte leaf: blob projection then a
// from_ne_bytes combine; no arm name reaches the IR.
unsigned read4(const struct Rec *p) { return p->u.ip4.a; }

// Arrow write, const offset 0: the value splits with to_ne_bytes and the
// bytes scatter over the blob window.
void write4(struct Rec *p, unsigned v) { p->u.ip4.a = v; }

// Runtime array-element leaf (the dominant lwIP shape, ip6.addr[k]): the
// index converts to an i64 cursor scaled by the 4-byte element size.
unsigned read6(const struct Rec *p, unsigned k) { return p->u.ip6.a[k]; }

void write6(struct Rec *p, unsigned k, unsigned v) { p->u.ip6.a[k] = v; }

// Constant element index folds into a compile-time cursor (a[3] = byte 12).
unsigned read6c(const struct Rec *p) { return p->u.ip6.a[3]; }

// One-byte leaf at const offset 16: a single blob subscript, no ne_bytes
// staging in either direction.
unsigned readz(const struct Rec *p) { return p->u.ip6.z; }
void writez(struct Rec *p, unsigned char b) { p->u.ip6.z = b; }

// DOT access on a local, and the pun itself: write through the ip4 arm,
// read the same bytes back through the ip6 arm's element 0.
unsigned local_pun(unsigned v) {
  struct Rec r = {0};
  r.u.ip4.a = v;
  return r.u.ip6.a[0];
}

// Compound assignment through an arm leaf is a read-modify-write over the
// same window: one from_ne_bytes load, the computation, one to_ne_bytes
// store.
void comp(struct Rec *p, unsigned k) { p->u.ip4.a += k; }

// ++ on a one-byte leaf: subscript load, add, subscript store — still no
// ne_bytes staging.
void bump(struct Rec *p) { p->u.ip6.z++; }

// An arm access on a GLOBAL record rides the ordinary staged-copy
// machinery: whole-value load, byte view on the staged copy, whole-value
// store-back on the write side.
void gw(unsigned v) { g.u.ip4.a = v; }

unsigned gr(void) { return g.u.ip4.a; }

// No arm spelling anywhere after the last body either.
