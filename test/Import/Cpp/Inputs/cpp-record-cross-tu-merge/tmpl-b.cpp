#include "tmpl.h"
int from_a(int);
int main(int argc, char **) {
  Box b(argc + 3);
  return b.get() + from_a(argc);
}
