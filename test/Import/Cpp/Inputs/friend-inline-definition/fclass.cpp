struct W;
struct V {
  int x;
  friend class W;
};
struct W {
  int y;
};
int use(int n) {
  V a;
  a.x = n;
  W w;
  w.y = n + 1;
  return a.x + w.y;
}
