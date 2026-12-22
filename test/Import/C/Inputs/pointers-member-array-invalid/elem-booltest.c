// The same in condition position.
struct H { int *m[4]; };
struct H g;
int main(void) {
  if (g.m[0])
    return 1;
  return 0;
}
