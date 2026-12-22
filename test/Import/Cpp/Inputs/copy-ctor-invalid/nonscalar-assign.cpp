// The memberwise image covers scalar fields only: a RECORD member would need
// the member's own assignment semantics recursively, which is exactly the
// shape FR-112's Inner-with-user-operator= channel arrives through.
struct P {
  int x;
  int y;
};
struct Holder {
  P p;
  int n;
};
int use(int n) {
  Holder a;
  Holder b;
  a.n = n;
  a.p.x = 1;
  a.p.y = 2;
  b.n = 0;
  b = a;
  return b.n + b.p.x;
}
