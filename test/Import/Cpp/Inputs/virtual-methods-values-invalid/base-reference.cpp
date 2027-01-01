struct B {
  int k;
  virtual int f() { return 1 + k; }
};
struct D : B {
  int f() override { return 3 + k; }
};
int use(int n) {
  D d;
  d.k = n;
  B &r = d;
  return r.f();
}
