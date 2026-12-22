#include <array>
struct S {
  std::array<int, 4> a;
  int &operator[](int i) { return a[i]; }
};
int use(int n) {
  S s;
  s.a[0] = n;
  return s[0];
}
