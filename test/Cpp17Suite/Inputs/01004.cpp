#include <print>

struct Base {
  int x;
  explicit Base(int v) : x(v) {}
  int get() const { return x; }
  void bump(int d) { x += d; }
};

struct Derived : Base {
  int y;
  Derived(int a, int b) : Base(a), y(b) {}
  int sum() const { return get() + y; }
  int scaled() const { return x * 3 + y; }
  void grow(int d) { x += d; bump(d); y += d; }
  int viaThis() const { return this->get() + this->x; }
  int viaQualified() const { return Base::get(); }
};

struct Third : Derived {
  int z;
  Third(int a, int b, int c) : Derived(a, b), z(c) {}
  int total() const { return get() + x + y + z; }
};

int main() {
  Derived d(3, 4);
  std::println("{}", d.sum());
  std::println("{}", d.scaled());
  d.grow(2);
  std::println("{} {}", d.get(), d.y);
  std::println("{}", d.viaThis());
  std::println("{}", d.viaQualified());
  Third t(10, 20, 30);
  std::println("{}", t.total());
  std::println("{}", t.sum());
  return 0;
}
