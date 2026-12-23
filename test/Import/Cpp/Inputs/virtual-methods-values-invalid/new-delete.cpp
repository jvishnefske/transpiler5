struct S {
  int k;
  virtual int f() { return k; }
};
int use(int n) {
  auto *p = new S;
  p->k = n;
  int r = p->k;
  delete p;
  return r;
}
