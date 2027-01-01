int use(void) {
  int a = 1;
  auto f = [a](int x) { return a + x; };
  auto g = f;
  return g(1);
}
