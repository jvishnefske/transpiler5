struct T {
  int v;
  explicit T(int x) : v(x) {}
  T(const T &o) : v(o.v + 1) {}
  T &operator=(const T &o) {
    v = o.v + 1;
    return *this;
  }
  ~T() { v = 0; }
};
T named(int x) {
  T t(x);
  return t;
}
