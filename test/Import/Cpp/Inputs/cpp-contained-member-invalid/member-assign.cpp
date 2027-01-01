struct Inner {
  int v;
  Inner() = default;
  Inner(const Inner &o) : v(o.v + 1) {}
  ~Inner() { v = 0; }
  Inner &operator=(const Inner &o) {
    v = o.v + 1;
    return *this;
  }
};
int use(int n) {
  Inner a;
  Inner b;
  a.v = n;
  b.v = 0;
  b = a;
  return b.v;
}
