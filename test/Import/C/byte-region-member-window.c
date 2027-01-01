// RUN: emitrust-import-c %S/Inputs/byte-region-member-window/param.c | FileCheck %S/Inputs/byte-region-member-window.c.checks --check-prefix=PARAM --implicit-check-not=emitrust.struct_def
// RUN: emitrust-import-c %S/Inputs/byte-region-member-window/local.c | FileCheck %S/Inputs/byte-region-member-window.c.checks --check-prefix=LOCAL --implicit-check-not=emitrust.struct_def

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

// Input file Inputs/byte-region-member-window/param.c.

// The helper images arrive as safe Rust.

// Input file Inputs/byte-region-member-window/local.c.
