struct Inner {
  int v;
  explicit Inner(int x) : v(x) {}
  Inner(const Inner &o) : v(o.v + 1) {}
  Inner &operator=(const Inner &o) = default;
  ~Inner() = default;
};
struct Outer {
  Inner i;
  explicit Outer(int x) : i(x) {}
};
int use(int n) {
  Outer a(n);
  Outer b = a;
  return b.i.v;
}
