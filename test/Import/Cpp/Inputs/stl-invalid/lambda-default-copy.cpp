int use(void) {
  int a = 1;
  auto f = [=](int x) { return a + x; };
  return f(1);
}
