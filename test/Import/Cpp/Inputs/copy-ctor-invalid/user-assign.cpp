struct U {
  int v;
  U() = default;
  U(const U &o) : v(o.v + 1) {}
  ~U() { v = 0; }
  U &operator=(const U &o) {
    v = o.v + 1;
    return *this;
  }
};
int use(int n) {
  U a;
  U b;
  a.v = n;
  b.v = 0;
  b = a;
  return b.v;
}
