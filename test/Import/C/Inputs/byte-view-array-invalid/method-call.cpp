// A C++ method that writes through its byte-slice parameter. The
// method-call path has no post-call flush, so the i8 -> u8 view refuses
// rather than dropping the store into the copy and leaving `a` stale.
#include <print>

struct S {
  int v;
  void take(unsigned char *b, int n) {
    b[0] = 1;
    v = n;
  }
};
int main() {
  S s;
  char a[4];
  s.v = 0;
  a[0] = 1;
  a[1] = 2;
  a[2] = 3;
  a[3] = 4;
  s.take((unsigned char *)a, 4);
  std::println("{} {}", s.v, static_cast<int>(a[0]));
  return 0;
}
