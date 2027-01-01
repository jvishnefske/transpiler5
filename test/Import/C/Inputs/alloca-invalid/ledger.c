int stack_block(void) {
  int *p;
  p = (int *)__builtin_alloca_with_align(16, 32);
  p[0] = 1;
  return p[0];
}
int fine(int a) { return a * 2; }
