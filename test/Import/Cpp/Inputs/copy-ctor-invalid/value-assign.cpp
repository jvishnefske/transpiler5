// The memberwise lowering is statement-position ONLY: the operator's `T&`
// result has no representation, so a VALUE use keeps a located rejection --
// with the honest wording, not the pre-W2.23 "omitted from class" message.
struct T {
  int v;
};
int take(T x) { return x.v; }
int use(int n) {
  T a;
  T b;
  a.v = n;
  return take(b = a);
}
