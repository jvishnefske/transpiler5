struct Rec {
  int a;
  int b;
};
struct Wrap {
  struct Rec r;
};
static int local_w(struct Wrap w) { return w.r.a * w.r.b; }
int field_b(int s) {
  struct Wrap w;
  w.r.a = s;
  w.r.b = s + 1;
  return local_w(w);
}

