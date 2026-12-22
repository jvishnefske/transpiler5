struct Pure {
  int x;
  virtual int f() = 0;
};
struct Impl : Pure {
  int f() override { return 5 + x; }
};
int use(int n) {
  Impl i;
  i.x = n;
  return i.Pure::f();
}
