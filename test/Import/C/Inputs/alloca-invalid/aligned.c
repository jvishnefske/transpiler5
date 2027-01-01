int f(void) {
  int *p;
  p = (int *)__builtin_alloca_with_align(16, 32);
  p[0] = 1;
  return p[0];
}
