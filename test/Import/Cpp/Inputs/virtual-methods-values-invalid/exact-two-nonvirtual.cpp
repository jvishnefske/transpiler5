// The NON-virtual sibling rides past the fence to the deref and keeps
// the historical multi-object wording (struct-pointer-methods-invalid's
// MULTIOBJ, unchanged for a polymorphic class).
struct S {
  int k;
  virtual int f() { return 1 + k; }
  int g() const { return 2 + k; }
};
int use(int n) {
  S a;
  S b;
  a.k = n;
  b.k = n + 1;
  const S *p = &a;
  if (n) p = &b;
  return p->g();
}
