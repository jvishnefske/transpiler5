// FR-62 (slice 1): the `AddressOfGlobal` edge kind. Pins the compatibility
// contract: taking a global's address KEEPS recording `ReadsGlobal` exactly
// as before AND additionally records `AddressOfGlobal`, so an existing
// consumer sees no change while a new one can compute "read-only,
// address-never-taken" as ReadsGlobal-minus-AddressOfGlobal. The shapes and
// what each must produce:
//  - a plain scalar read is `ReadsGlobal` only;
//  - `&g` is BOTH edges, from a function body and from a global initializer;
//  - array-to-pointer decay of a global array USED AS A VALUE (returned,
//    passed as an argument, or initializing a pointer global) is BOTH edges
//    -- the decayed pointer is the array's address escaping;
//  - a subscript READ `g[i]` is `ReadsGlobal` only: the decay in its base
//    feeds the subscript and the emitted Rust indexes the global directly,
//    so no address escapes;
//  - `&g[i]` (address of a SUBOBJECT) is BOTH edges -- the element address
//    escapes the global's storage;
//  - a compound assignment stays `ReadsGlobal` + `WritesGlobal`, no
//    `AddressOfGlobal`.
// The kind is appended to the enumeration, so it sorts LAST in each item's
// edge block and every pre-existing edge line is byte-identical.
// RUN: emitrust-cc --emit=item-graph %s -o - | FileCheck %S/Inputs/item-graph-address-of.c.checks

int watched;
int cell;
int table[4];
int grid[3];
int *tip = table;

int plain_read(void) { return watched; }

void bump(void) { watched += 2; }

int *take_address(void) { return &cell; }

int *decay_value(void) { return table; }

int subscript_read(int i) { return grid[i]; }

int *elem_address(void) { return &table[1]; }

int consume(const int *p) { return p[0]; }

int pass_arg(void) { return consume(table); }
