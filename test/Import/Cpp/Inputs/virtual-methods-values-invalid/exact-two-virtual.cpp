// The exact-type twin of the soundness floor: two objects of ONE
// polymorphic type. The dynamic types agree, so devirt would happen to
// be right -- but the gate keys on the single-object REGION FACT, not on
// type agreement, and a multi-bound pointer keeps the fence.
struct S {
  int k;
  virtual int f() { return 1 + k; }
};
int use(int n) {
  S a;
  S b;
  a.k = n;
  b.k = n + 1;
  S *p = &a;
  if (n) p = &b;
  return p->f();
}
