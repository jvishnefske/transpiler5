// RUN: split-file %s %t
// RUN: emitrust-import-c %t/param.c | FileCheck %S/Inputs/byte-region-member-window.c.checks --check-prefix=PARAM --implicit-check-not=emitrust.struct_def
// RUN: emitrust-import-c %t/local.c | FileCheck %S/Inputs/byte-region-member-window.c.checks --check-prefix=LOCAL --implicit-check-not=emitrust.struct_def

// FR-91: member-array arguments and byte-family regions on a
// BYTE-REGION root (CTS-BR: every scalar leaf `unsigned char`) ride
// the byte-region machinery instead of rejecting at the decay. A
// byte-region record has no member PLACES — the object is one flat
// `!emitrust.array<Nxui8>` region and a `struct *` parameter over it
// is a `&[u8]`/`&mut [u8]` slice — so the FR-74/86 typed member
// matcher rightly declines its chains; historically that dropped the
// tiny-AES-c shapes (`KeyExpansion(ctx->RoundKey, key)`,
// `memcpy(ctx->Iv, iv, n)`, `memcpy(buffer, ctx->Iv, n)`, aes.c
// 221/226/231/549) into the located ArrayToPointerDecay rejection.
// The byte-region model already expresses the argument exactly: the
// member is the region base at its constant layout byte offset
// (`resolveByteRegionRef`), and `emitrust.slice_of` takes a START
// cursor, so the argument is an OPEN-ENDED window
// `slice_of [mut] %region[cursor + constOff]`. Over-wide windows are
// faithful because every byte-family helper carries an explicit count
// and slice-param callees never read a length. Aliasing keys on the
// ROOT with an EMPTY field path: windows of one region share ONE
// slice place, so a second window of the same root in one call
// collides (two `slice_of`s of one place with a mut is rustc E0502 —
// the FR-74 disjoint-sibling two-borrow admission does NOT transfer
// to byte-region roots), while the byte-family same-root pair rides
// `copy_within` on the whole region with ABSOLUTE byte cursors
// (memmove's overlap-correct semantics). This deliberately MOVES the
// FR-87/FR-89-pinned all-u8 boundary forward: the single-window
// shapes flip from the decay rejection to working code (see
// byte-region-member-window-invalid.c for what stays located).

//--- param.c
// ARROW root through a byte-region `struct *` parameter — the aes.c
// shapes verbatim. The param is the deref'd `lvalue<slice<ui8>>` with
// an FR-71 runtime byte cursor; every window is `cursor + constOff`.
#include <string.h>
typedef unsigned char u8;
struct Ctx { u8 RoundKey[176]; u8 Iv[16]; };

static void expand(u8 *rk, const u8 *key) { rk[0] = key[0]; }

// Slice ARGUMENT position (KeyExpansion): a mut window at region
// offset 0 — the cursor load alone (byteRegionOffset folds `+ 0`).
void init(struct Ctx *ctx, const u8 *key) {
  expand(ctx->RoundKey, key);
}

// Byte-family DST window (memcpy dst `ctx->Iv`): region offset 176,
// u8 helper image; the src is the ordinary shared slice param region.
void set_iv(struct Ctx *ctx, const u8 *iv) {
  memcpy(ctx->Iv, iv, 16);
}

// SHARED SRC window through a CONST byte-region param (aes.c:549:
// `memcpy(buffer, ctx->Iv, n)`): the window borrow is shared — a mut
// window through a shared region is declined (see the invalid file).
void out_iv(const struct Ctx *ctx, u8 *buffer) {
  memcpy(buffer, ctx->Iv, 16);
}

// memset over a window: the u8 fill image.
void wipe(struct Ctx *ctx) {
  memset(ctx->Iv, 0, 16);
}

// Same-root memmove with RUNTIME offsets (`&ctx->Iv[0]`,
// `&ctx->Iv[k]`): ONE whole-region mut borrow at cursor 0 plus both
// ABSOLUTE byte cursors through `copy_within` — the FR-87 image, only
// the window base differs.
void shift(struct Ctx *ctx, unsigned k, unsigned n) {
  memmove(&ctx->Iv[0], &ctx->Iv[k], n);
}

// Same-root CROSS-FIELD memcpy (`ctx->Iv`, `ctx->RoundKey`): the two
// windows are views of ONE slice place, so the two-borrow form is
// E0502 — the pair rides the same whole-region `copy_within` with the
// fields' absolute region offsets (176 and 0). memmove semantics
// refine C's undefined overlapping memcpy; here the fields are
// disjoint by layout, so the copy is byte-exact.
void mix(struct Ctx *ctx) {
  memcpy(ctx->Iv, ctx->RoundKey, 16);
}

// The helper images arrive as safe Rust.

//--- local.c
// DOT root over a LOCAL byte-region struct: the region place is the
// flat byte array itself, windows are constant offsets into it.
#include <string.h>
typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };

static void win(u8 *p) { p[0] = 1; }

int main(void) {
  struct B s;
  // memset window at offset 0 over the 16-byte region.
  memset(s.a, 1, 8);
  // Slice ARGUMENT window of the second field: constant offset 8.
  win(s.b);
  // OFFSET spelling `s.a + 2` folds into the window cursor: 0 + 2.
  memset(s.a + 2, 0, 4);
  // Same-root cross-field memcpy: whole-region `copy_within`,
  // absolute cursors 8 (dst field) and 0 (src field).
  memcpy(s.b, s.a, 8);
  // memcmp: both windows SHARED — two shared views of one place
  // coexist.
  return memcmp(s.a, s.b, 8) & 1;
}
