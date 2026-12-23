int use(void) {
  int a = 1;
  auto f = [a](int x) mutable {
    a += x;
    return a;
  };
  return f(1);
}
