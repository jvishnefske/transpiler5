#include "ns.h"
int from_a(int);
int main(int argc, char **argv) {
  ns::Box b;
  b.v = argc + 3;
  return b.get() + from_a(argc);
}
