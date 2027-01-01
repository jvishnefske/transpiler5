/* The native oracle's entry point for ../c-abi-exports-mixed-case-dlopen.c: this translation unit is the
   library source itself followed by the shared driver, so every call in the
   driver binds to the C function directly and the file-scope statics behave
   the way C says. The dlopen leg runs the SAME driver from the host, so the
   two outputs are comparable by construction. */
#include <stdio.h>
#include "../c-abi-exports-mixed-case-dlopen.c"
#include "c-abi-exports-mixed-case-driver.h"

int main(int argc, char **argv) {
  (void)argv;
  run_driver(argc);
  return 0;
}
