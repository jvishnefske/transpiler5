struct Buf {
  int a;
};
static int local_use(struct Buf b) { return b.a; }
int f1(int seed) {
  struct Buf b;
  b.a = seed + 11;
  return local_use(b);
}

