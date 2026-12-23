struct Rec {
  int a;
};
extern struct Rec shared_rec;
struct Rec shared_rec;
int glob_a(void) { return shared_rec.a; }

