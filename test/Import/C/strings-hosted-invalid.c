// RUN: not emitrust-import-c %S/Inputs/strings-hosted-invalid/strstr-call.c 2>&1 | FileCheck %s --check-prefix=STRSTR
// RUN: not emitrust-import-c %S/Inputs/strings-hosted-invalid/strcpy-value.c 2>&1 | FileCheck %s --check-prefix=STRCPYVALUE
// RUN: not emitrust-import-c %S/Inputs/strings-hosted-invalid/strcpy-alias.c 2>&1 | FileCheck %s --check-prefix=STRCPYALIAS
// RUN: not emitrust-import-c %S/Inputs/strings-hosted-invalid/strcpy-into-literal.c 2>&1 | FileCheck %s --check-prefix=STRCPYLIT
// RUN: not emitrust-import-c %S/Inputs/strings-hosted-invalid/strchr-value.c 2>&1 | FileCheck %s --check-prefix=STRCHRVALUE

// C99-48 / CTS-L1 boundaries: <string.h> shapes outside the hosted subset
// keep located rejections.

// A <string.h> function outside the curated table (strstr here) keeps the
// system-header rejection.
// Input file Inputs/strings-hosted-invalid/strstr-call.c.
// STRSTR: strstr-call.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: call to 'strstr' declared in a system header

// C's strcpy returns the destination pointer, which has no decomposed
// representation; the copy functions are statement-position only. (With
// the standard char* prototype the pointer-region analysis rejects the
// binding first; the K&R-style int declaration reaches the call check.)
// Input file Inputs/strings-hosted-invalid/strcpy-value.c.
// STRCPYVALUE: strcpy-value.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: strcpy return value must be unused

// Source and destination rooted in the same object would alias the
// mutable destination borrow.
// Input file Inputs/strings-hosted-invalid/strcpy-alias.c.
// STRCPYALIAS: strcpy-alias.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: strcpy source and destination point into the same object 'a'

// A string literal region is read-only; it cannot be a copy destination.
// Input file Inputs/strings-hosted-invalid/strcpy-into-literal.c.
// STRCPYLIT: strcpy-into-literal.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: a string literal region cannot be a mutable string argument

// A strchr result reaching a consumption the model has no place for keeps
// a located rejection. FR-230 moved this boundary FORWARD, it did not
// loosen it: a pointer BINDING is now admitted (the search is a param-0
// nullable cursor return, pinned in strchr-cursor-bind.c) and the shapes
// that are still refused are pinned in strchr-cursor-bind-invalid.c. A
// DISCARDED result -- below -- has nowhere at all to carry the non-null
// flag, so it stays here.
// Input file Inputs/strings-hosted-invalid/strchr-value.c.
// STRCHRVALUE: strchr-value.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: a strchr result must feed a pointer binding, a printf '%s' argument or a comparison against a null pointer
