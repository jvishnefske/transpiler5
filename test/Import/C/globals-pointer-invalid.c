// RUN: not emitrust-ast-probe local-bind %S/Inputs/globals-pointer-invalid/local-bind.c 2>&1 | FileCheck %s --check-prefix=LOCALBIND
// RUN: emitrust-ast-probe --shape local-bind %S/Inputs/globals-pointer-invalid/local-bind.c | FileCheck %s --check-prefix=LOCALBIND-SHAPE
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/multi-object.c 2>&1 | FileCheck %s --check-prefix=MULTIOBJ
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/copy-to-local.c 2>&1 | FileCheck %s --check-prefix=COPY
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/addr-of-global-ptr.c 2>&1 | FileCheck %s --check-prefix=ADDROF
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/pass-to-fn.c 2>&1 | FileCheck %s --check-prefix=PASSFN
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/unbound.c 2>&1 | FileCheck %s --check-prefix=UNBOUND
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/null-init.c 2>&1 | FileCheck %s --check-prefix=NULLINIT
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/string-literal.c 2>&1 | FileCheck %s --check-prefix=STRLIT
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/multi-alloc.c 2>&1 | FileCheck %s --check-prefix=MULTIALLOC
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/static-local.c 2>&1 | FileCheck %s --check-prefix=STATICLOCAL
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/string-write.c 2>&1 | FileCheck %s --check-prefix=STRWRITE
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/string-null.c 2>&1 | FileCheck %s --check-prefix=STRNULL
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/string-wide.c 2>&1 | FileCheck %s --check-prefix=STRWIDE
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/string-nonascii.c 2>&1 | FileCheck %s --check-prefix=STRNONASCII
// RUN: not emitrust-import-c %S/Inputs/globals-pointer-invalid/string-object-join.c 2>&1 | FileCheck %s --check-prefix=STROBJ

// CTS-P4 boundaries: every pointer-typed global must resolve to exactly
// one global region base. Each file below exercises one located rejection.

// The borrow-escape case: a global pointer bound to a local object would
// store a borrow that outlives the object's scope — the exact program
// rustc refuses. Rejected at the binding site.
// LOCALBIND: local-bind.c:5:{{[0-9]+}}: error: unsupported: global pointer bound to local object 'x' (the borrow would outlive the object)

// Input file Inputs/globals-pointer-invalid/local-bind.c. Static analysis
// reports a global keeping the address of a local in every spelling, so the
// file declares x static and the `local-bind` case makes it an automatic
// local of f, exactly the AST of the spelling this part pins
// (LOCALBIND-SHAPE).
// LOCALBIND-SHAPE-LABEL: case:
// LOCALBIND-SHAPE: DeclStmt 'x' 'int'{{$}}
// LOCALBIND-SHAPE: BinaryOperator 'int *' prvalue '='
// LOCALBIND-SHAPE-LABEL: parsed:
// LOCALBIND-SHAPE: DeclStmt 'x' 'int' static

// A global pointer rebound across two distinct global objects cannot
// decompose into a single (base, cursor) pair; the diagnostic names both
// objects and both binding sites.
// MULTIOBJ: multi-object.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer 'g' would join objects '{{[ab]}}' and '{{[ab]}}' into one region
// MULTIOBJ: note: bound to '{{[ab]}}' here
// MULTIOBJ: note: bound to '{{[ab]}}' here

// Input file Inputs/globals-pointer-invalid/multi-object.c.

// Copying a global pointer would couple a local cursor cell to the stored
// global cursor; rejected at the copy.
// COPY: copy-to-local.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copying a global pointer variable

// Input file Inputs/globals-pointer-invalid/copy-to-local.c.

// `&g` would let the pointer escape the decomposition.
// ADDROF: addr-of-global-ptr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: taking the address of a pointer variable

// Input file Inputs/globals-pointer-invalid/addr-of-global-ptr.c.

// Passing a global-based pointer to a function would pass a borrow of the
// staged local copy, not of the global itself.
// PASSFN: pass-to-fn.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: passing a pointer into a global variable to a function

// Input file Inputs/globals-pointer-invalid/pass-to-fn.c.

// A referenced global pointer that is never bound anywhere has no region.
// UNBOUND: unbound.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer variable 'g' has no known target object

// Input file Inputs/globals-pointer-invalid/unbound.c.

// Decomposed pointers have no null value (CTS-P8 scope).
// NULLINIT: null-init.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant assigned to a pointer variable

// Input file Inputs/globals-pointer-invalid/null-init.c.

// A file-scope string-literal *initializer* is supported (CTS-L3), but a
// *body* binding to a literal stays rejected: only the constant
// initializer path synthesizes the module-level read-only backing.
// STRLIT: string-literal.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer bound to a string literal

// Input file Inputs/globals-pointer-invalid/string-literal.c.

// Two distinct allocation sites cannot share one backing array.
// MULTIALLOC: multi-alloc.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer bound to multiple allocations

// Input file Inputs/globals-pointer-invalid/multi-alloc.c.

// Pointer-typed function-local statics keep the historical rejection: the
// global pointer model only covers file-scope variables.
// STATICLOCAL: static-local.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-typed global variable

// Input file Inputs/globals-pointer-invalid/static-local.c.

// A literal-initialized global pointer's region is read-only (writing a C
// string literal is UB); any write through it rejects at the write, even
// when the write is the pointer's only body mention (CTS-L3).
// STRWRITE: string-write.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: write through a pointer to a string literal (the literal is read-only)

// Input file Inputs/globals-pointer-invalid/string-write.c.

// Nullable literal regions are outside the CTS-P8 scope, matching the
// function-local literal-region policy.
// STRNULL: string-null.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant assigned to a pointer into a string literal

// Input file Inputs/globals-pointer-invalid/string-null.c.

// Only ordinary (byte) literals have the module-level backing shape; a
// wide literal bound to a pointer stays rejected.
// STRWIDE: string-wide.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: non-ordinary string literal bound to a pointer

// Input file Inputs/globals-pointer-invalid/string-wide.c.

// The literal backing keeps the C99-28 ASCII policy at file scope, like
// the CTS-P1 function-local backing.
// STRNONASCII: string-nonascii.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: non-ASCII byte in string literal bound to a pointer

// Input file Inputs/globals-pointer-invalid/string-nonascii.c.

// A literal initializer and a body binding to a real object are two
// region base kinds; the pointer cannot range over both.
// STROBJ: string-object-join.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer 'g' bound to multiple objects

// Input file Inputs/globals-pointer-invalid/string-object-join.c.
