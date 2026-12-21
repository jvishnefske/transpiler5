int f(int x) {
  __builtin_va_list ap;
  return x + (int)sizeof(ap);
}
