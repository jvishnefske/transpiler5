struct B {
  int v = 0;
  B() = default;
  B(const B &o) : v(o.v + 1) {}
  B &operator=(const B &o) {
    v = o.v + 1;
    return *this;
  }
  B(B &&o) noexcept : v(o.v) {}
  B &operator=(B &&o) noexcept {
    v = o.v;
    return *this;
  }
  ~B() { v = -1; }
};
int useB() {
  B a;
  B b(a);
  return b.v;
}
