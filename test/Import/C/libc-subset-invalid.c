// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/exp-call.c 2>&1 | FileCheck %s --check-prefix=EXP
// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/log-call.c 2>&1 | FileCheck %s --check-prefix=LOG
// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/pow-call.c 2>&1 | FileCheck %s --check-prefix=POW
// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/llabs-call.c 2>&1 | FileCheck %s --check-prefix=LLABS
// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/strcoll-call.c 2>&1 | FileCheck %s --check-prefix=STRCOLL
// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/memmove-value.c 2>&1 | FileCheck %s --check-prefix=MEMMOVEVALUE
// RUN: not emitrust-import-c %S/Inputs/libc-subset-invalid/atoi-scalar.c 2>&1 | FileCheck %s --check-prefix=ATOISCALAR

// C99-48 boundaries of the curated libc subset: functions outside the
// curation keep located rejections, and the curated ones reject shapes
// outside the region/statement model.

// exp/log/pow are rejected by policy, not omission: C imposes no accuracy
// requirement on them, libm implementations disagree in the last bits,
// and rustc may constant-fold through a different libm than the C
// reference — no bit-exact safe-Rust mapping can be argued (contrast the
// IEEE-exact fabs/sqrt/floor/ceil, which every conforming implementation
// computes identically).
// Input file Inputs/libc-subset-invalid/exp-call.c.
// EXP: exp-call.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: 'exp' has no bit-exact Rust mapping

// Input file Inputs/libc-subset-invalid/log-call.c.
// LOG: log-call.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: 'log' has no bit-exact Rust mapping

// Input file Inputs/libc-subset-invalid/pow-call.c.
// POW: pow-call.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: 'pow' has no bit-exact Rust mapping

// An uncurated <stdlib.h> function keeps the system-header use-site
// rejection.
// Input file Inputs/libc-subset-invalid/llabs-call.c.
// LLABS: llabs-call.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to 'llabs' declared in a system header; not part of the supported C subset

// So does an uncurated <string.h> function.
// Input file Inputs/libc-subset-invalid/strcoll-call.c.
// STRCOLL: strcoll-call.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to 'strcoll' declared in a system header; not part of the supported C subset

// memmove's char* result has no decomposed representation; like memcpy it
// is statement-position only. (The K&R-style int declaration reaches the
// call check, as in the memcpy negative.)
// Input file Inputs/libc-subset-invalid/memmove-value.c.
// MEMMOVEVALUE: memmove-value.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: memmove return value must be unused

// atoi requires a char region (a char array, a literal backing, or a
// pointer into either); the address of a scalar is rejected.
// Input file Inputs/libc-subset-invalid/atoi-scalar.c.
// ATOISCALAR: atoi-scalar.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: the address of a scalar object is not a string region
