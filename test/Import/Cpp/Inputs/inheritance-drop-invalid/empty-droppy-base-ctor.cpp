#include <print>
struct Shape {
  Shape() { std::println("shape ctor"); }
  ~Shape() { trace_drop_Shape(); }
  Shape(const Shape &) = delete;
  Shape &operator=(const Shape &) = delete;
  void trace_drop_Shape() const noexcept { std::println("~Shape"); }
};
struct Circle : Shape {
  int r;
  explicit Circle(int v) : Shape(), r(v) {}
};
int use(int n) {
  Circle c(n);
  return c.r;
}
