struct N {
  int v;
  explicit N(int x) : v(x) {}
  // A stealing copy (the auto_ptr shape): it empties its source, which is
  // what the non-const reference is for.
  N(N &o) : v(o.v) { o.v = 0; }
  N &operator=(const N &o) {
    v = o.v + 1;
    return *this;
  }
  ~N() { v = 0; }
};
int use(int n) {
  N m(n);
  return m.v;
}
