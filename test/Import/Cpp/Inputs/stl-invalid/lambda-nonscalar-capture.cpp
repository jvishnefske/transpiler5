struct Pt { int x; int y; };
int use(void) {
  Pt p = {1, 2};
  auto f = [p]() { return p.x + p.y; };
  return f();
}
