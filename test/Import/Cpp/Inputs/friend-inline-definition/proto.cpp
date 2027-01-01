struct V {
  int x;
  friend V operator+(const V &a, const V &b);
};
V operator+(const V &a, const V &b) { V r; r.x = a.x + b.x; return r; }
int use(int n) {
  V a;
  a.x = n;
  V b;
  b.x = n + 1;
  V c = a + b;
  return c.x;
}
