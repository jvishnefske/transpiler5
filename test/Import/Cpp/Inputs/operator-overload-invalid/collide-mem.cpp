struct S {
  int v;
  int pad;
  bool op_eq(const S &o) const { return v == o.v; }
  bool operator==(const S &o) const { return v == o.v; }
};
int use(int n) {
  S a;
  S b;
  a.v = n;
  b.v = n;
  return a.op_eq(b) ? 1 : 0;
}
