template <typename F> int apply(F f) { return f(1); }
int use(void) {
  int a = 1;
  auto f = [a](int x) { return a + x; };
  return apply(f);
}
