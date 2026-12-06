/* gx: ghidra.h -- the law-3b reference prelude for Ghidra 12.1.2 pseudo-C.
 *
 *   clang -std=c11 -w -include ghidra.h <decompiled.c>
 *
 * Policy (plan §7): typedefs, libc *declarations*, and a closed, enumerated set
 * of `static inline` builtins -- each with a one-to-one `gx::` helper in the
 * emitted Rust and zero `unsafe`.  Nothing else.  If a decompile needs more
 * than a typedef or a trivial inline, that is a Kernel rule, not a prelude hack.
 *
 * Deliberately NOT here, and why (all measured in spike S3):
 *   - program globals (`g_tab`, `table`): emitted as an `extern` block by the
 *     corpus generator from Ghidra's own recovered types, per decompile.  They
 *     are program data, not language.
 *   - `main`'s signature: fixed at decompile time by retyping `main` to
 *     `int main(int,char**)` in Ghidra before export (ApplyFunctionSignatureCmd),
 *     not by a `#define main` here.
 *   - 16-byte / SIMD values (`undefined1 auVar[16]`, `._0_8_`, ZEXT216,
 *     pshuflw): a located `unsupported:` rejection, per plan §3.
 */
#ifndef GX_GHIDRA_H
#define GX_GHIDRA_H

/* libc declarations.  These add no semantics: a decompile that calls printf
 * really does call printf, and `stdin` really is libc's `stdin`.  Without them
 * clang hard-errors (undeclared identifier / -Werror=implicit-function-declaration). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <math.h>
#include <stdbool.h>   /* measured: Ghidra emits `while( true )` and `bool` */

/* ---- Ghidra's size-only types ---- */
typedef unsigned char      undefined;
typedef unsigned char      undefined1;
typedef unsigned short     undefined2;
typedef unsigned int       undefined4;
typedef unsigned long long undefined8;
typedef unsigned char      byte;
typedef unsigned short     word;
typedef unsigned int       dword;
typedef unsigned long long qword;

/* ---- Ghidra's C-ish aliases (all four observed in the S3 corpus) ---- */
typedef unsigned short     ushort;
typedef unsigned int       uint;
typedef unsigned long      ulong;
typedef unsigned char      uchar;
typedef unsigned long long ulonglong;
typedef long long          longlong;

/* `code` is Ghidra's opaque instruction type, reached only through `code *` /
 * `code **`, i.e. as a function pointer.  Unprototyped on purpose: every
 * indirect call site in a decompile carries its own argument list. */
typedef unsigned long long (*code)();

/* `processEntry` is a calling-convention prefix (`void processEntry _start(...)`),
 * not a type.  Erasing it is the one textual concession; it changes no columns
 * because the preprocessor does it, not us. */
#define processEntry

/* ---- the builtin family (plan §5: one monomorphic gx:: helper each) ---- */
static inline unsigned short     CONCAT11(unsigned char  h, unsigned char  l) { return (unsigned short)(((unsigned short)h << 8) | (unsigned short)l); }
static inline unsigned int       CONCAT22(unsigned short h, unsigned short l) { return ((unsigned int)h << 16) | (unsigned int)l; }
static inline unsigned long long CONCAT44(unsigned int   h, unsigned int   l) { return ((unsigned long long)h << 32) | (unsigned long long)l; }
static inline unsigned long long CONCAT71(unsigned long long h, unsigned char l) { return (h << 8) | (unsigned long long)l; }

static inline unsigned int   SUB84(unsigned long long x, int off) { return (unsigned int)(x >> (off * 8)); }
static inline unsigned short SUB82(unsigned long long x, int off) { return (unsigned short)(x >> (off * 8)); }
static inline unsigned char  SUB81(unsigned long long x, int off) { return (unsigned char)(x >> (off * 8)); }
static inline unsigned short SUB42(unsigned int   x, int off)     { return (unsigned short)(x >> (off * 8)); }
static inline unsigned char  SUB41(unsigned int   x, int off)     { return (unsigned char)(x >> (off * 8)); }
static inline unsigned char  SUB21(unsigned short x, int off)     { return (unsigned char)(x >> (off * 8)); }

static inline unsigned long long ZEXT48(unsigned int   x) { return (unsigned long long)x; }
static inline unsigned long long ZEXT28(unsigned short x) { return (unsigned long long)x; }
static inline unsigned long long ZEXT18(unsigned char  x) { return (unsigned long long)x; }
static inline unsigned int       ZEXT24(unsigned short x) { return (unsigned int)x; }
static inline unsigned int       ZEXT14(unsigned char  x) { return (unsigned int)x; }
static inline unsigned short     ZEXT12(unsigned char  x) { return (unsigned short)x; }

static inline unsigned long long SEXT48(unsigned int   x) { return (unsigned long long)(long long)(int)x; }
static inline unsigned long long SEXT28(unsigned short x) { return (unsigned long long)(long long)(short)x; }
static inline unsigned long long SEXT18(unsigned char  x) { return (unsigned long long)(long long)(signed char)x; }
static inline unsigned int       SEXT24(unsigned short x) { return (unsigned int)(int)(short)x; }
static inline unsigned int       SEXT14(unsigned char  x) { return (unsigned int)(int)(signed char)x; }
static inline unsigned short     SEXT12(unsigned char  x) { return (unsigned short)(short)(signed char)x; }

#endif /* GX_GHIDRA_H */
