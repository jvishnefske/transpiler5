// Wave-1 gate: TU-level functions only. A self-contained try inside a
// method would work mechanically, but it is unverified surface; FR-112's
// containment turns the rejection into the omission warning and the call
// site stays the hard error.
int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
class M {
public:
  int shielded(int x) const {
    int r = 0;
    try {
      r = thrower(x);
    } catch (int e) {
      r = e;
    }
    return r;
  }
};
int main() {
  M m;
  int ok = 0;
  try {
    ok = thrower(1);
  } catch (int e) {
    ok = e;
  }
  return m.shielded(1) + ok;
}
