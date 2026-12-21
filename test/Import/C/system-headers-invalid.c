// RUN: not emitrust-import-c %S/Inputs/system-headers-invalid/perror-call.c 2>&1 | FileCheck %s --check-prefix=PERROR
// RUN: not emitrust-import-c %S/Inputs/system-headers-invalid/stdin-ref.c 2>&1 | FileCheck %s --check-prefix=STDIN
// RUN: not emitrust-import-c %S/Inputs/system-headers-invalid/addr-of.c 2>&1 | FileCheck %s --check-prefix=ADDROF
// RUN: not emitrust-import-c %S/Inputs/system-headers-invalid/main.c -isystem %S/Inputs/system-headers-invalid/sys 2>&1 | FileCheck %s --check-prefix=SYSVAR
// RUN: not emitrust-import-c %S/Inputs/system-headers-invalid/main.c -I %S/Inputs/system-headers-invalid/sys 2>&1 | FileCheck %s --check-prefix=PROJHDR
// RUN: emitrust-import-c %S/Inputs/system-headers-invalid/unref.c -isystem %S/Inputs/system-headers-invalid/sys | FileCheck %s --check-prefix=UNREF

// C99-39: system-header declarations are skipped at import time, so using
// one must be rejected at the use site with a located diagnostic naming the
// symbol. The same header on the `-I` path is a project header and keeps
// the eager whole-file import (its unsupported declaration is rejected even
// when unreferenced), while on `-isystem` only actual uses are rejected.

// Input file Inputs/system-headers-invalid/perror-call.c.
// PERROR: perror-call.c:3:3: error: unsupported: call to 'perror' declared in a system header; not part of the supported C subset

// Input file Inputs/system-headers-invalid/stdin-ref.c.
// A FILE* use trips the pointer-expression rejections before the name
// lookup; the diagnostic is still located at the use site (the truth test
// of a data pointer is now the CTS-P8 null check, so the rejection names
// the unresolvable target instead).
// STDIN: stdin-ref.c:3:7: error: unsupported: pointer variable 'stdin' has no known target object

// Input file Inputs/system-headers-invalid/addr-of.c.
// ADDROF: addr-of.c:3:20: error: unsupported: taking the address of 'abs' declared in a system header; not part of the supported C subset

// Input file Inputs/system-headers-invalid/sys/sysdecls.h.

// Input file Inputs/system-headers-invalid/main.c.
// SYSVAR: main.c:3:10: error: unsupported: reference to 'sys_counter' declared in a system header; not part of the supported C subset
// PROJHDR: sysdecls.h:{{[0-9]+}}:{{[0-9]+}}: error: unsupported
// PROJHDR-NOT: system header

// Input file Inputs/system-headers-invalid/unref.c.
// The same unsupported header declarations, never referenced: the import
// succeeds and the module carries only the main-file symbol.
// UNREF-NOT: sys_anon
// UNREF: func.func @c_main
// UNREF-NOT: sys_anon
