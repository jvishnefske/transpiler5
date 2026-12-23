struct Vec2 {
  int x;
  Vec2 &operator+=(const Vec2 &o) {
    x = x + o.x;
    return *this;
  }
};
int use(int n) {
  Vec2 a;
  Vec2 b;
  a.x = n;
  b.x = n + 1;
  a.operator+=(b);
  return a.x;
}
