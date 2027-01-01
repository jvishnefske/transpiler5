#include <math.h>

int main(void) {
  double x = 1.5;
  double y = sin(x);
  double z = sin(2);
  if (y < z) {
    return 1;
  }
  return 0;
}
