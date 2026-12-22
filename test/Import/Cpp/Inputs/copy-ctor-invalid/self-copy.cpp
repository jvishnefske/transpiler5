struct S {
  int v;
  explicit S(int x) : v(x) {}
  S(const S &o) : v(1) { (void)o; }
  S &operator=(const S &o) {
    v = o.v + 1;
    return *this;
  }
  ~S() { v = 0; }
};
int use(int n) {
  S b = b;
  return b.v + n;
}
