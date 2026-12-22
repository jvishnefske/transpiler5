struct Rec {
  int a;
};
int consume_ptr(const struct Rec *r);
int consume_ptr(const struct Rec *r) { return r->a; }

