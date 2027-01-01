struct Buf {
  int a;
  int b;
};
static int local_use(struct Buf b) { return b.a * b.b; }
int f2(int seed) {
  struct Buf b;
  b.a = seed + 3;
  b.b = seed + 4;
  return local_use(b);
}

