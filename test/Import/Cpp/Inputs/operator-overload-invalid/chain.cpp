struct S {
  int v;
  S operator+(const S &o) const {
    S r;
    r.v = v + o.v;
    return r;
  }
};
int use(int n) {
  S a;
  S b;
  S c;
  a.v = n;
  b.v = 1;
  c.v = 2;
  S d = a + b + c;
  return d.v;
}
