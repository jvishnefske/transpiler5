struct S {
  int v;
  S operator++(int) {
    S r;
    r.v = v;
    v = v + 1;
    return r;
  }
};
int use(int n) {
  S s;
  s.v = n;
  S t = s++;
  return t.v;
}
