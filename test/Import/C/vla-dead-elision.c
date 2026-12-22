// CTS-F (00207): an UNREFERENCED variable-length array local whose size
// expression is side-effect-free is ELIDED at import: the object never
// materializes (no array-typed emitrust.variable reaches the IR), the
// size expression is dropped, and the rest of the function imports
// untouched. Referenced VLAs — and VLAs whose size expression has side
// effects, even when the object is unused — keep the verbatim rejection
// (see vla-dead-elision-invalid.c).
// RUN: emitrust-ast-probe dead-vlas %s > %t.vla.mlir
// RUN: FileCheck %S/Inputs/vla-dead-elision.c.checks < %t.vla.mlir
// RUN: emitrust-ast-probe --twin dead-vlas %s > %t.plain.mlir
// RUN: diff %t.plain.mlir %t.vla.mlir
// RUN: emitrust-ast-probe --shape dead-vlas %s | FileCheck %S/Inputs/vla-dead-elision.c.checks --check-prefix=DEADVLA
//
// Static analysis reports an unused local in every spelling, and the dead
// VLA is exactly that, so the functions below are written without it and
// emitrust-ast-probe's `dead-vlas` case declares `char test[argc];` and
// `char scratch[(n + 1) * 2];` as their first statements, the AST clang
// builds for 00207's spelling (the DEADVLA checks pin both declarations).
// The diff shows elision leaves exactly the module of the function
// without the VLA.

extern int printf(const char *, ...);

// The 00207 f1 shape (its VLA from the probe): the dead VLA disappears
// while the if(0)-label backward goto, the argc-- flow, and the print!
// survive unchanged.
void f1(int argc)
{
  if(0)
    label:
      printf("boom!\n");
  if(argc-- == 0)
    return;
  goto label;
}

// A dead VLA with a compound — but still side-effect-free — size
// expression is elided the same way; the remaining body is untouched.
int dead_compound(int n) {
  return n + 7;
}
