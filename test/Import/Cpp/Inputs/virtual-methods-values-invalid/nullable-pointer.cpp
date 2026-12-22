// A NULLABLE region (a null constant ever assigned): still one bound
// object, but the devirt gate keys on the plain degenerate binding only
// -- the Option-of-cursor shape keeps the fence (conservative; a null
// deref is UB, so admitting it would be legal, but nothing measures it).
struct S {
  int k;
  virtual int f() { return 1 + k; }
};
int use(int n) {
  S s;
  s.k = n;
  S *p = &s;
  if (n)
    p = nullptr;
  return p ? p->f() : 0;
}
