// A throw inside a CONSTRUCTOR stays rejected (wave-2 at the earliest: a
// throwing constructor has no half-constructed-object image).
int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
class C {
public:
  int v;
  explicit C(int x) {
    if (x)
      throw 7;
    v = x;
  }
};
int main() {
  C c(0);
  int ok = 0;
  try {
    ok = thrower(1);
  } catch (int e) {
    ok = e;
  }
  return c.v + ok;
}
