// RUN: not emitrust-import-c %S/Inputs/malloc-region-string-fn-invalid/struct-alloc.c 2>&1 | FileCheck %s --check-prefix=STRUCTALLOC
// RUN: not emitrust-import-c %S/Inputs/malloc-region-string-fn-invalid/int-alloc.c 2>&1 | FileCheck %s --check-prefix=INTALLOC
// RUN: not emitrust-import-c %S/Inputs/malloc-region-string-fn-invalid/pool-handle.c 2>&1 | FileCheck %s --check-prefix=POOL
// RUN: not emitrust-import-c %S/Inputs/malloc-region-string-fn-invalid/memcpy-same-alloc.c 2>&1 | FileCheck %s --check-prefix=MEMCPYSAME
// RUN: not emitrust-import-c %S/Inputs/malloc-region-string-fn-invalid/strcpy-same-alloc.c 2>&1 | FileCheck %s --check-prefix=STRCPYSAME
// RUN: not emitrust-import-c %S/Inputs/malloc-region-string-fn-invalid/strchr-alloc.c 2>&1 | FileCheck %s --check-prefix=STRCHRALLOC

// FR-146 frontier. Admitting ALLOCATION-BACKED regions as <string.h>
// arguments admits exactly the byte-typed, distinct-allocation shapes the
// existing helpers render as safe Rust; everything on the other side of
// that line keeps a LOCATED rejection. Every one of these inputs
// SEGFAULTED the importer before the FR (a null `VarDecl` dereferenced
// while formatting the region rejection in `emitCharRegionSlice`), which
// is why they are pinned here: a crash has no location, no wording, and
// no recovery, and it is the regression this file exists to prevent.
//
// Note that all six inputs are plain strict-mode C with no flags — the
// crash was never `--recover`-specific.

// A malloc'd STRUCT pointer (the uthash `memset(node, 0, sizeof *node)`
// shape, inside its for loop): the allocation's backing is a
// `[1 x !emitrust.struct<...>]`, not a byte array, so there is no byte
// region to borrow. Rejects with the historical char-array wording.
// Input file Inputs/malloc-region-string-fn-invalid/struct-alloc.c.
// STRUCTALLOC: struct-alloc.c:8:5: error: unsupported: string function argument must designate a char array

// A malloc'd `int *` is a typed-integer allocation. The FR-97 word-splat
// memset image covers LOCAL typed ARRAYS and member arrays only (it
// explicitly excludes backing-region pointers), so a typed allocation
// keeps the char-array rejection rather than silently taking a byte
// image over a differently-sized element.
// Input file Inputs/malloc-region-string-fn-invalid/int-alloc.c.
// INTALLOC: int-alloc.c:5:3: error: unsupported: string function argument must designate a char array

// A promoted node-pool HANDLE (W4.2e Part B / FR-39): its backing is the
// shared `emitrust.collection` place, not an array place, so it declines
// to the same located rejection instead of being borrowed as bytes.
// Input file Inputs/malloc-region-string-fn-invalid/pool-handle.c.
// POOL: pool-handle.c:8:5: error: unsupported: string function argument must designate a char array

// Source and destination in the SAME allocation. Two allocation regions
// have no named base to collide on — the historical same-object check
// compares `VarDecl`s, and both are null here — so the collision is
// caught on the backing place instead. The array `copy_within`
// refinement is unavailable (a pointer's cursor into an allocation is
// not a provable whole region), and the naive two-borrow form is rustc
// E0502, so the pair rejects located.
// Input file Inputs/malloc-region-string-fn-invalid/memcpy-same-alloc.c.
// MEMCPYSAME: memcpy-same-alloc.c:5:3: error: unsupported: memcpy source and destination point into the same allocation

// The str*-family caller has the same collision and the same wording.
// Input file Inputs/malloc-region-string-fn-invalid/strcpy-same-alloc.c.
// STRCPYSAME: strcpy-same-alloc.c:5:3: error: unsupported: strcpy source and destination point into the same allocation

// A `strchr` result printed with `%s` re-slices at the found index, and
// that re-slice keeps only the base and the literal backing — an
// allocation region has neither, so the printed region resolves to
// nothing. It rejects located (this is the shape that would need the
// allocation backing threaded through the strchr re-slice; out of scope
// here, where the invariant is only that no shape crashes).
// Input file Inputs/malloc-region-string-fn-invalid/strchr-alloc.c.
// STRCHRALLOC: strchr-alloc.c:7:18: error: unsupported: string function argument over a pointer with no importable region

// The three splits that once lived here — passing an allocation-backed
// pointer to a USER-DEFINED function, in its shared, mutable and typed
// spellings — were the second null-base crash site (`emitBorrowArgument`)
// and FR-146 pinned them as `unsupported: passing a pointer into a heap
// allocation as a slice argument`, because the caller's aliasing guard is
// keyed on the argument's `VarDecl` root and an allocation region has
// none. FR-147 gave that guard a second, BACKING-keyed identity, so the
// pin moved FORWARD rather than loosening: those exact inputs now import
// (test/Import/C/malloc-region-slice-arg.c, with the byte diff in
// test/EndToEnd/malloc-region-slice-arg.c), and every shape the new key
// cannot separate — `f(p, p)`, `f(p, p + 1)`, `f(p, q)` after `q = p`, and
// an indirect call, which does not key on the backing at all — is a
// located rejection in test/Import/C/malloc-region-slice-arg-invalid.c.
// Nothing about the crash regression is lost: a null `VarDecl` dereference
// on those inputs fails those files exactly as loudly as it fails this one.
