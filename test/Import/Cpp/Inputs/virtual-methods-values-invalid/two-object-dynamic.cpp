// THE soundness floor of devirtualization: one base pointer, two objects
// of DIFFERENT dynamic types -- the case where resolving the call
// against either object's type would miscompile the other path. The
// relaxed peel admits BOTH bindings, so the wall is the planner's
// multi-base uniformity check: derived objects viewed as the base are
// not degenerate objects of the pointee type, so the JOIN rejection
// names both objects and both sites (the W2.19 spike verified this
// fence is what keeps the single-object devirt sound).
struct A {
  int a;
  virtual int get() { return a; }
};
struct D1 : A {
  int get() override { return a + 1; }
};
struct D2 : A {
  int get() override { return a + 2; }
};
int use(int k) {
  D1 d1;
  d1.a = k;
  D2 d2;
  d2.a = k + 1;
  A *p = &d1;
  if (k) p = &d2;
  return p->get();
}
