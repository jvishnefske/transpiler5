#include <math.h>

int main(void) {
  double y = tgamma(4.0);
  if (y > 0.0) {
    return 1;
  }
  return 0;
}
