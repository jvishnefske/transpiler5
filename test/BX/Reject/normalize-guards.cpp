// FR-254: the normalizer's guards under --normalize, each a LOCATED refusal at
// the loop naming why its rewrite would be unsound -- never a silently
// different program. A `continue` bound to the rewritten loop is refused (in
// C++ it runs the `for`'s step, or jumps to the do-while's test; in the
// `while` form either would be skipped); a `continue` bound to a NESTED loop
// is fine. A `for` with a condition variable has no rule. A step that is a
// comma expression was refused inside the rewritten loop until FR-285's R6
// split it into statements; it is rewritten now. The OFF run pins that without
// --normalize the same loops keep the pre-FR-254 refusals byte-for-byte.
// RUN: not %emitrust-bx --normalize %s -o %t.rs 2> %t.err
// RUN: FileCheck %s --input-file=%t.err
// RUN: FileCheck --check-prefix=NOTE %s --input-file=%t.err
// RUN: grep -c "error: unsupported:" %t.err | FileCheck --check-prefix=COUNT %s
// RUN: not test -e %t.rs
// RUN: not %emitrust-bx %s 2>&1 | FileCheck --check-prefix=OFF %s
// COUNT: {{^}}3{{$}}
#include <cstdio>

int f(int n) {
    int s = 0;
    // CHECK: normalize-guards.cpp:[[@LINE+2]]:5: error: unsupported: `for` loop with a `continue` bound to it (normalize for->while: the `while` form's `continue` would skip the step)
    // OFF: normalize-guards.cpp:[[@LINE+1]]:5: error: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)`
    for (int i = 0; i < n; i += 2) {
        if (i == 4) {
            continue;
        }
        s += i;
    }
    // CHECK-NEXT: normalize-guards.cpp:[[@LINE+2]]:5: error: unsupported: do-while loop with a `continue` bound to it (normalize do-while: the `while (true)` form's `continue` would skip the condition)
    // OFF-NEXT: normalize-guards.cpp:[[@LINE+1]]:5: error: unsupported: do-while loop
    do {
        n -= 1;
        if (n == 2) {
            continue;
        }
        s += n;
    } while (n > 0);
    // CHECK-NEXT: normalize-guards.cpp:[[@LINE+2]]:5: error: unsupported: `for` loop with a condition variable (normalize for->while: no rule)
    // OFF-NEXT: normalize-guards.cpp:[[@LINE+1]]:5: error: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)`
    for (int t = 0; int r = n - s; t += r) {
        s += t;
    }
    // the `continue` is bound to the nested canonical `for`: this loop IS
    // rewritten, and (FR-285 R6) its step's comma operator is split into two
    // statements, so nothing is refused here under --normalize any more
    // NOTE: normalize-guards.cpp:[[@LINE+4]]:5: note: normalized: for->while
    // NOTE-NEXT: normalize-guards.cpp:[[@LINE+3]]:28: note: normalized: comma-stmt
    // NOTE-NOT: note:
    // OFF-NEXT: normalize-guards.cpp:[[@LINE+1]]:5: error: unsupported: `for` loop outside the canonical counting form `for (int i = a; i < b; ++i)`
    for (int i = 0; i < n; i += 1, i += 1) {
        for (int j = 0; j < 3; ++j) {
            if (j == 1) {
                continue;
            }
            s += j;
        }
    }
    return s;
}
