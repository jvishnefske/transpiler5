// A QUALIFIED call through a devirtualizable pointer: C++ binds
// `p->A::get()` STATICALLY to A's body, so devirtualizing to D's
// override would be a miscompile -- the gate skips qualified callees and
// the fence holds. Deliberate over-reject: admitting the static bind is
// a future carve-out, and this pin is what keeps it from flipping
// silently.
struct A {
  int a;
  virtual int get() { return a; }
};
struct D : A {
  int c;
  int get() override { return c; }
};
int use(int n) {
  D d;
  d.a = n;
  d.c = n + 1;
  A *p = &d;
  return p->A::get();
}
