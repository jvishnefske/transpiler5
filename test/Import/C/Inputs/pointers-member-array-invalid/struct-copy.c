// A whole-record copy carries no per-instance facts; the copy's slots are
// as unresolvable as the source's.
struct H { int *m[2]; };
int main(void) {
  struct H s = {0};
  struct H d = s;
  return d.m[0] != 0;
}
