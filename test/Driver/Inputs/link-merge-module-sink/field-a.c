struct Rec {
  int a;
};
struct Wrap {
  struct Rec r;
};
int use_wrap(struct Wrap w);
int use_wrap(struct Wrap w) { return w.r.a; }

