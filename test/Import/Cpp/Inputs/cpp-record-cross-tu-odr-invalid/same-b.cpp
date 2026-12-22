struct M {
  int v;
  int get() const { return v + 100; }
};
int use_s2(int x) {
  M a;
  a.v = x;
  return a.get();
}
