// REQUIRES: cargo
// FR-122: the cross-TU record dedup key folds in the ODR hash of the
// member surface, and this file holds the two EndToEnd ends of that fix.
//
// THE REJECTION LEGS (both TU orders): the idiomatic-rename channel --
// POD `struct c` in one TU, droppy `struct C` in another, DISTINCT C++
// types with fully defined native behavior -- used to byte-diff DIRTY in
// both orders with zero diagnostics: droppy-first inserted a phantom
// `dtor C 6` after `pod 6`; POD-first deleted the legitimate `dtor C 2`.
// Both crate builds exited 0, which is exactly why compile-clean evidence
// can never clear a codegen change. The full --emit=crate --build
// pipeline must now refuse this input LOUDLY in both orders -- these legs
// pin the rejection that replaced the measured silent miscompile.
//
// THE BYTE-DIFF LEG: the legitimate merge that must SURVIVE the sharpened
// key -- one droppy header (dtor + method) included by two TUs. Its
// stdout is diffed byte for byte against the clang++-built native; the
// printing dtor makes drop presence, drop order, and the merged method body
// all directly observable, and every value derives from argc so constant
// folding cannot pre-compute the answers. This leg passing also proves
// getODRHash is stable across the separate per-TU ASTContexts (a
// divergent hash would turn this merge into a rejection).
//
// Probe shape constraints (measured): droppy objects sit at FUNCTION
// scope (W2.17's scope gate rejects inner-block dtor objects before the
// dedup is ever reached) and each TU uses distinct function names (the
// duplicate-function rejection fires before any struct logic otherwise).
// RUN: not emitrust-cc --emit=crate %S/Inputs/cpp-cross-tu-record-odr/droppy.cpp %S/Inputs/cpp-cross-tu-record-odr/pod.cpp %S/Inputs/cpp-cross-tu-record-odr/main.cpp -o %t.rej-df --crate-name odr_rej --build 2>&1 | FileCheck %s --check-prefix=REJ-DF
// RUN: not emitrust-cc --emit=crate %S/Inputs/cpp-cross-tu-record-odr/pod.cpp %S/Inputs/cpp-cross-tu-record-odr/droppy.cpp %S/Inputs/cpp-cross-tu-record-odr/main.cpp -o %t.rej-pf --crate-name odr_rej --build 2>&1 | FileCheck %s --check-prefix=REJ-PF
// RUN: emitrust-cc --emit=crate %S/Inputs/cpp-cross-tu-record-odr/keep-a.cpp %S/Inputs/cpp-cross-tu-record-odr/keep-b.cpp %S/Inputs/cpp-cross-tu-record-odr/keep-main.cpp -o %t.crate --crate-name odr_keep --build
// RUN: clang++ -std=c++23 %S/Inputs/cpp-cross-tu-record-odr/keep-a.cpp %S/Inputs/cpp-cross-tu-record-odr/keep-b.cpp %S/Inputs/cpp-cross-tu-record-odr/keep-main.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/odr_keep > %t.rust.out
// RUN: diff %t.native.out %t.rust.out

// The translation units live in Inputs/cpp-cross-tu-record-odr/: pod.cpp,
// droppy.cpp and main.cpp for the rejection legs; keep.h, keep-a.cpp,
// keep-b.cpp and keep-main.cpp for the byte-diff leg.

// REJ-DF: pod.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: conflicting definition of struct 'C' with a different shape in another translation unit
// REJ-PF: droppy.cpp:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: conflicting definition of struct 'C' with a different shape in another translation unit
