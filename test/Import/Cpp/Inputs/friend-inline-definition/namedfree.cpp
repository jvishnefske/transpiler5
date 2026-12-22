struct V {
  int x;
};
int total(const V &a) { return a.x + 1; }
int use(int n) {
  V a;
  a.x = n;
  return total(a);
}
