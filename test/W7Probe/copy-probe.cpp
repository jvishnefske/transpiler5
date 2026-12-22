// scratch probe (scan branch only): rule-of-five spellings
#include <print>

struct D {
  int id;
  explicit D(int i) : id(i) {}
  D(const D &) = delete;
  D &operator=(const D &) = delete;
  ~D() { id = 0; }
};

struct E {
  int v = 0;
  explicit E(int x) : v(x) {}
  E(const E &) = default;
  E &operator=(const E &) = default;
  E(E &&) noexcept = default;
  E &operator=(E &&) noexcept = default;
  ~E() { v = 1; }
};

int main() {
  D d(1);
  E e(2);
  E f = e;
  std::println("{} {} {}", d.id, e.v, f.v);
  return 0;
}
