struct Rec {
  int a;
  int b;
};
int consume_ptr(const struct Rec *r);
int ptr_b(int s) {
  struct Rec r;
  r.a = s;
  r.b = s + 1;
  return consume_ptr(&r);
}

