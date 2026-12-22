// Cpp17Suite 01002: class-template monomorphization -- one class template
// with a constructor and a const method, instantiated at two distinct
// types (int and double), plus a two-parameter template instantiated at
// both argument orders (so the suffix codes must join in template-
// parameter declaration order). Every instantiation is named by class
// template argument deduction from its constructor arguments.
#include <print>

template <typename T>
struct Box {
  T v;
  explicit Box(T x) : v(x) {}
  T get() const { return v; }
  void bump(T d) { v = v + d; }
};

template <typename A, typename B>
struct Pair2 {
  A a;
  B b;
  Pair2(A x, B y) : a(x), b(y) {}
  A first() const { return a; }
  B second() const { return b; }
};

int main() {
  Box bi(7);
  Box bd(1.25);
  bi.bump(3);
  bd.bump(0.25);
  Pair2 p(4, 2.5);
  Pair2 q(0.5, 9);
  std::println("{} {:.2f} {} {:.2f} {:.2f} {}", bi.get(), bd.get(), p.first(),
               p.second(), q.first(), q.second());
  return 0;
}
