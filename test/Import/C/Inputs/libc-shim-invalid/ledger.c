#include <math.h>
#include <stdio.h>
#include <stdlib.h>
void uses_abort(int n) {
  if (n < 0)
    abort();
  printf("%d\n", n);
}
float uses_expf(float x) { return expf(x); }
double uses_pow(double x) { return pow(x, 2.0); }
int fine(int a) { return a * 2; }
