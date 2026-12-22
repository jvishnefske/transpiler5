#include "odr.h"
int odr_b(int s) {
  struct Cfg c = {s};
  return use_cfg(c);
}
