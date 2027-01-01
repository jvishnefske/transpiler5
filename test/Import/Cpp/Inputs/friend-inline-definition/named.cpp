// A NAMED friend function was lost through the identical channel (measured
// pre-fix: "call to unimported function 'total'"), so it is admitted with
// the operators rather than left as a second silent hole.
struct V {
  int x;
  friend int total(const V &a) { return a.x + 1; }
};
int use(int n) {
  V a;
  a.x = n;
  return total(a);
}
