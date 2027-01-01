#include <print>

int bump(int &x) {
  x = x + 1;
  return x;
}

int main() {
  int i = 1;
  std::println("{1} {0}", i, bump(i));
  return 0;
}
