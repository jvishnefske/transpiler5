// RUN: not emitrust-import-c %S/Inputs/fnptr-devirt-invalid/reassigned.c 2>&1 | FileCheck %s --check-prefix=REASSIGNED
// RUN: not emitrust-import-c %S/Inputs/fnptr-devirt-invalid/nonhosted.c 2>&1 | FileCheck %s --check-prefix=NONHOSTED
// RUN: not emitrust-import-c %S/Inputs/fnptr-devirt-invalid/stdout-arg.c 2>&1 | FileCheck %s --check-prefix=STDOUTARG
// RUN: not emitrust-import-c %S/Inputs/fnptr-devirt-invalid/stdout-store.c 2>&1 | FileCheck %s --check-prefix=STDOUTSTORE

// CTS-S (00189) rejections: static devirtualization only covers a global
// function pointer that is never reassigned anywhere in the TU and whose
// target is representable (an in-TU function, or a hosted variadic like
// fprintf routed to the printf machinery). Everything else keeps the
// existing located rejections, and `stdout` / FILE* values stay rejected
// everywhere EXCEPT the swallowed first-argument slot of a devirtualized
// fprintf call.

// Input file Inputs/fnptr-devirt-invalid/reassigned.c.
// REASSIGNED: reassigned.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: variadic function pointer type

// Input file Inputs/fnptr-devirt-invalid/nonhosted.c.
// NONHOSTED: nonhosted.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: variadic function pointer type

// Input file Inputs/fnptr-devirt-invalid/stdout-arg.c.
// STDOUTARG: stdout-arg.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer variable 'stdout' has no known target object

// Input file Inputs/fnptr-devirt-invalid/stdout-store.c.
// STDOUTSTORE: stdout-store.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copying a global pointer variable
