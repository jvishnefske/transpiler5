// A throw inside a METHOD in a TU whose throw plan is ACTIVE: the method
// never joins the closure, so its throw takes the cannot-propagate
// rejection, which FR-112's containment turns into the omission WARNING;
// the call site is the hard error. The pair is the pin — the loudness
// this frontier's safety argument rests on.
int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
class S {
public:
  int get(int k) const {
    if (k == 0)
      throw 3;
    return k;
  }
};
int main() {
  S s;
  int ok = 0;
  try {
    ok = thrower(1);
  } catch (int e) {
    ok = e;
  }
  return s.get(0) + ok;
}
