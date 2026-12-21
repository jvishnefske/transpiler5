// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-write.c 2>&1 | FileCheck %s --check-prefix=WRITE
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-read.c 2>&1 | FileCheck %s --check-prefix=READ
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-deref.c 2>&1 | FileCheck %s --check-prefix=DEREF
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-arrow.c 2>&1 | FileCheck %s --check-prefix=ARROW
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-nonconst.c 2>&1 | FileCheck %s --check-prefix=NONCONST
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-addrof.c 2>&1 | FileCheck %s --check-prefix=ADDROF
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-arg.c 2>&1 | FileCheck %s --check-prefix=ARG
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/whole-member-arg.c 2>&1 | FileCheck %s --check-prefix=WHOLEARG
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-arith.c 2>&1 | FileCheck %s --check-prefix=ARITH
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-incdec.c 2>&1 | FileCheck %s --check-prefix=INCDEC
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-return.c 2>&1 | FileCheck %s --check-prefix=RETURN
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-nulltest.c 2>&1 | FileCheck %s --check-prefix=NULLTEST
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-booltest.c 2>&1 | FileCheck %s --check-prefix=BOOLTEST
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-compare.c 2>&1 | FileCheck %s --check-prefix=COMPARE
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-toint.c 2>&1 | FileCheck %s --check-prefix=TOINT
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-printp.c 2>&1 | FileCheck %s --check-prefix=PRINTP
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-printstr.c 2>&1 | FileCheck %s --check-prefix=PRINTSTR
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/elem-callfn.c 2>&1 | FileCheck %s --check-prefix=CALLFN
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/memset-member.c 2>&1 | FileCheck %s --check-prefix=MEMSETMEMBER
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/memset-record.c 2>&1 | FileCheck %s --check-prefix=MEMSETRECORD
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/struct-copy.c 2>&1 | FileCheck %s --check-prefix=COPY
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/global-read.c 2>&1 | FileCheck %s --check-prefix=GLOBALREAD
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/local-addr-init.c 2>&1 | FileCheck %s --check-prefix=LOCALADDRINIT
// RUN: not emitrust-import-c %S/Inputs/pointers-member-array-invalid/local-scalar-init.c 2>&1 | FileCheck %s --check-prefix=LOCALSCALARINIT

// FR-107 admits the TYPE of a pointer-ARRAY struct member (`T *m[N]` is
// `[i64; N]`, see pointers-member-array.c) and NOTHING ELSE. Rejection is
// a feature: the whole design rests on the invariant that no element USE
// may reach emission, because no element is ever bound to a target object
// and the stored slots are all-zero regardless of what the source wrote.
// If any arm below stopped rejecting, the emitted crate would read a
// literal 0 as if it were a pointer — a silent miscompile.
//
// Each file pins one element-use shape, with the EXACT wording the built
// tool produces today. Several land on pre-existing residual rejections
// rather than an FR-107-specific message; that is deliberate — this file
// exists to prove they are REACHED, so a later change that routes an
// element use somewhere else cannot lose the diagnostic silently.
//
// The GLOBALREAD arm is the load-bearing one. `struct H g = {{&a,&b}}`
// IMPORTS, folding both elements to literal 0 with no binding recorded
// (pinned in pointers-member-array.c). That image is only correct
// because reading it back rejects; this arm is the other half of that
// pair and must never be weakened.

// Input file Inputs/pointers-member-array-invalid/elem-write.c.
// WRITE: elem-write.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: assignment to this pointer expression

// Input file Inputs/pointers-member-array-invalid/elem-read.c.
// READ: elem-read.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/pointers-member-array-invalid/elem-deref.c.
// DEREF: elem-deref.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-arrow.c.
// ARROW: elem-arrow.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-nonconst.c.
// NONCONST: elem-nonconst.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-addrof.c.
// ADDROF: elem-addrof.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-to-pointer variable assigned a value that is not the address of a local pointer variable

// Input file Inputs/pointers-member-array-invalid/elem-arg.c.
// ARG: elem-arg.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/whole-member-arg.c.
// WHOLEARG: whole-member-arg.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: a cursor argument must be the address of a decomposed pointer local

// Input file Inputs/pointers-member-array-invalid/elem-arith.c.
// ARITH: elem-arith.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-incdec.c.
// INCDEC: elem-incdec.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: ++/-- on this pointer expression

// Input file Inputs/pointers-member-array-invalid/elem-return.c.
// RETURN: elem-return.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: returned pointer value (only a returned function address has a representation; a cursor into a callee-local region would dangle)

// Input file Inputs/pointers-member-array-invalid/elem-nulltest.c.
// NULLTEST: elem-nulltest.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-booltest.c.
// BOOLTEST: elem-booltest.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-compare.c.
// COMPARE: elem-compare.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/elem-toint.c.
// TOINT: elem-toint.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported cast (PointerToIntegral)

// Input file Inputs/pointers-member-array-invalid/elem-printp.c.
// PRINTP: elem-printp.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported printf format specifier '%p'

// Input file Inputs/pointers-member-array-invalid/elem-printstr.c.
// PRINTSTR: elem-printstr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: printf '%s' argument must be a string literal or a char array

// Input file Inputs/pointers-member-array-invalid/elem-callfn.c.
// CALLFN: elem-callfn.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported cast (BitCast)

// Input file Inputs/pointers-member-array-invalid/memset-member.c.
// MEMSETMEMBER: memset-member.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (ArrayToPointerDecay)

// Input file Inputs/pointers-member-array-invalid/memset-record.c.
// MEMSETRECORD: memset-record.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: the address of a scalar object is not a string region

// Input file Inputs/pointers-member-array-invalid/struct-copy.c.
// COPY: struct-copy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/global-read.c.
// GLOBALREAD: global-read.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported pointer cast (LValueToRValue)

// Input file Inputs/pointers-member-array-invalid/local-addr-init.c.
// LOCALADDRINIT: local-addr-init.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-array struct member initializer

// Input file Inputs/pointers-member-array-invalid/local-scalar-init.c.
// LOCALSCALARINIT: local-scalar-init.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-array struct member initializer
