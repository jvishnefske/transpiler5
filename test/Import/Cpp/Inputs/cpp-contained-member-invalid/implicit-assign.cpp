struct Inner {
  int v;
  Inner() = default;
  Inner(const Inner &o) : v(o.v + 1) {}
  ~Inner() = default;
  Inner &operator=(const Inner &o) {
    v = o.v + 1;
    return *this;
  }
};
struct Outer {
  Inner i;
  int w;
};
int use(int n) {
  Outer a;
  Outer b;
  a.i.v = n;
  a.w = 1;
  b.w = 2;
  b = a;
  return b.i.v + b.w;
}
