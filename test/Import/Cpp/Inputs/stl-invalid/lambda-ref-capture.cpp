int use(void) {
  int a = 1;
  auto f = [&a](int x) { return a + x; };
  return f(1);
}
