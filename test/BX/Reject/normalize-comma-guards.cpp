// FR-285 R6's guards under --normalize: only a comma in STATEMENT position is
// two statements. A comma used as a VALUE -- an initializer, an assignment's
// right side, a condition, a call argument -- discards its left operand but
// USES its right, which no statement spells, so each keeps the importer's own
// LOCATED refusal. The OFF run pins that without --normalize the statement
// comma keeps the same refusal byte for byte.
// RUN: not %emitrust-bx --normalize %s -o %t.rs 2> %t.err
// RUN: FileCheck %s --input-file=%t.err
// RUN: not %emitrust-bx %s 2>&1 | FileCheck --check-prefix=OFF %s
// CHECK: normalize-comma-guards.cpp:20:5: note: normalized: comma-stmt
// CHECK: normalize-comma-guards.cpp:21:14: error: unsupported: comma operator
// CHECK: normalize-comma-guards.cpp:22:11: error: unsupported: comma operator
// CHECK: normalize-comma-guards.cpp:23:10: error: unsupported: comma operator
// CHECK: normalize-comma-guards.cpp:26:26: error: unsupported: comma operator
// OFF: normalize-comma-guards.cpp:20:5: error: unsupported: comma operator
#include <cstdio>

int main() {
    int x = 1;
    x += 1, x *= 3;
    int y = (x += 1, x * 2);
    y += (x += 1, x * 2);
    if ((x += 1, x) > 3) {
        x = 0;
    }
    std::printf("%d\n", (x += 1, x));
    std::printf("%d\n", y);
    return 0;
}
