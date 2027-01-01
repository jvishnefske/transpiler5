struct Twin {
  int a;
  int b;
};
int use_p1(int x) {
  Twin t;
  t.a = x;
  t.b = x + 1;
  return t.a + t.b;
}
