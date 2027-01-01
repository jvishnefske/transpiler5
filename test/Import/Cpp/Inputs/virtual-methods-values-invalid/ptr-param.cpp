struct B {
  int k;
  virtual int f() { return 1 + k; }
};
int callit(B *p) { return p->f(); }
