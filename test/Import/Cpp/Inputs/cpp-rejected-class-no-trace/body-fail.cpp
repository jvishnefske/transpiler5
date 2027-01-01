// FR-112: the failure is in the BODY of an ORDINARY method, so the method
// is omitted and the CLASS stays. The struct, its default constructor and
// the untouched sibling method all emit; only the USER of the omitted
// method is stubbed, on the located call-site rejection.
struct C {
  int v;
  explicit C(int start) : v(start) {}
  int bad() const { return *(int *)(long)v; }
  int fine() const { return v + 1; }
};

int uses(int n) {
  C c(n);
  return c.bad();
}

int survivor(int n) { return n + 2; }
