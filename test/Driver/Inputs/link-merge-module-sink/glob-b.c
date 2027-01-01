struct Rec {
  int a;
  int b;
};
extern struct Rec shared_rec;
static int local_g(void) { return shared_rec.a + shared_rec.b; }
int glob_b(void) { return local_g(); }

