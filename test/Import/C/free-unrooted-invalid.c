// RUN: not emitrust-import-c %s 2>&1 | FileCheck %s

// W4.2e Part A: `free` of a pointer not rooted in a recognized local
// allocation has no modeled deallocation and is rejected located (a defined
// program only frees what it allocated; the model tracks only its own
// synthesized backings). The pointer here is a parameter: the caller owns
// the allocation, which lies outside the model, so this free has no
// synthesized backing to drop.
#include <stdlib.h>
void f(int *p) {
  free(p);
}
// CHECK: error: unsupported: free of a pointer not rooted in a recognized allocation
