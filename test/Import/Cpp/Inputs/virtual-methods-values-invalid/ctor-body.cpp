struct B {
  int r;
  virtual int f() { return 1; }
  B() { r = f(); }
};
int use() {
  B b;
  return b.r;
}
