struct B {
  int k;
  virtual int f() { return 1 + k; }
  int callf() { return f(); }
};
struct D : B {
  int f() override { return 3 + k; }
};
int use() {
  D d;
  d.k = 0;
  return d.callf();
}
