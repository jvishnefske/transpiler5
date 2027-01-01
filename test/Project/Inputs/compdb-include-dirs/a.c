#include "helper.h"

int main(void) { return scale(2); }

// CHECK: func.func @c_main
// CHECK: call @{{(tu0_)?}}scale

// NODB: error: 'helper.h' file not found
