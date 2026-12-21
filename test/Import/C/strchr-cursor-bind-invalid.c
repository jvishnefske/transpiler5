// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/diff.c 2>&1 | FileCheck %s --check-prefix=DIFF
// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/user-arg.c 2>&1 | FileCheck %s --check-prefix=USERARG
// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/global-bind.c 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/member-bind.c 2>&1 | FileCheck %s --check-prefix=MEMBER
// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/return-search.c 2>&1 | FileCheck %s --check-prefix=RETURN
// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/strstr-bind.c 2>&1 | FileCheck %s --check-prefix=STRSTR
// RUN: not emitrust-import-c %S/Inputs/strchr-cursor-bind-invalid/discarded.c 2>&1 | FileCheck %s --check-prefix=DISCARD

// The frontier AROUND FR-230's strchr cursor bind. Admitting the bind moved
// the boundary; these pin exactly where it now sits, so a later widening has
// to move a pin rather than quietly acquire a case.
//
// The distinction every unit below turns on: the bind gives the pointer a
// (region, cursor, non-null flag) decomposition, and that decomposition can
// only be consumed where the flag can be honoured. A pointer DIFFERENCE and
// a call ARGUMENT both discard the flag -- the callee has nowhere to put it
// -- so they stay refused rather than silently treating a failed search as
// index 0. A global or a struct member has no flag cell at all.
//
// `strstr` is the NEGATIVE CONTROL and the most important unit here: it
// proves the new region source is `strchr`/`strrchr`-specific and did not
// widen the analysis into "any library call returning a pointer".

// Input file Inputs/strchr-cursor-bind-invalid/diff.c.
// DIFF: diff.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: difference of possibly-null pointers

// Input file Inputs/strchr-cursor-bind-invalid/user-arg.c.
// USERARG: user-arg.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: possibly-null pointer passed as a function argument

// Input file Inputs/strchr-cursor-bind-invalid/global-bind.c.
// GLOBAL: global-bind.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: global pointer bound to local object 'a' (the borrow would outlive the object)

// Input file Inputs/strchr-cursor-bind-invalid/member-bind.c.
// MEMBER: member-bind.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer struct member assigned a non-address value

// Input file Inputs/strchr-cursor-bind-invalid/return-search.c.
// RETURN: return-search.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: returned pointer value

// Input file Inputs/strchr-cursor-bind-invalid/strstr-bind.c.
// STRSTR: strstr-bind.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

// Input file Inputs/strchr-cursor-bind-invalid/discarded.c.
// DISCARD: discarded.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: a strchr result must feed a pointer binding, a printf '%s' argument or a comparison against a null pointer
