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
