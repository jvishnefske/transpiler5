// FR-265: pins the wiring increment's honest FLOOR. The parsers DEFINE the
// subset, so until FR-267 lands one, every input is refused -- and the refusal
// must be LOCATED, must name the construct, and must write NO output file.
// That last line is the one that matters: a tool that rejects but still leaves
// a crate behind would let a later stage build something nobody vouched for.
// When FR-267 lands, this test is REPLACED by real Roundtrip/ coverage, not
// re-blessed.
// REQUIRES: emitrust-gx
// RUN: not emitrust-gx --emit=crate %s -o %t.crate 2> %t.err
// RUN: FileCheck %s --input-file=%t.err
// RUN: not test -e %t.crate
// CHECK: not-yet-parsed.c:1:1: error: unsupported: Ghidra pseudo-C input is not yet parsed

int main(void) { return 0; }
