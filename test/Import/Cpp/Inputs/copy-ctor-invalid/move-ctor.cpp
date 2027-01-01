struct M {
  int v;
  explicit M(int x) : v(x) {}
  M(const M &o) : v(o.v + 1) {}
  M(M &&o) noexcept : v(o.v) {}
  M &operator=(const M &o) {
    v = o.v + 1;
    return *this;
  }
  M &operator=(M &&o) noexcept {
    v = o.v;
    o.v = 0;
    return *this;
  }
  ~M() { v = 0; }
};
int use(int n) {
  M m(n);
  return m.v;
}
