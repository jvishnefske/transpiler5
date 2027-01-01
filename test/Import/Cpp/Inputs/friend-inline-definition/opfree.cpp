// The free spelling of the very same program: byte-identical emission is
// the acceptance criterion, so this file must stay a character-for-
// character copy of op.cpp with the operator moved out of the class.
struct V {
  int x;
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
