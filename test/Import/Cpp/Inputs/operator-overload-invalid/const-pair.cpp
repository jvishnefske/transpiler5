struct S {
  int v;
  int operator()(int i) { return v + i; }
  int operator()(int i) const { return v - i; }
};
int use(const S s) { return s(1); }
