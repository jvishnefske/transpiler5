struct M {
  int v;
  int get() const { return v; }
};
int use_s1(int x) {
  M a;
  a.v = x;
  return a.get();
}
