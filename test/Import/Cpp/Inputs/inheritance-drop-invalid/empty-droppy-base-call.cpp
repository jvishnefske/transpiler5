#include <print>
struct Shape {
  ~Shape() { trace_drop_Shape(); }
  Shape() = default;
  Shape(const Shape &) = delete;
  Shape &operator=(const Shape &) = delete;
  void trace_drop_Shape() const noexcept { std::println("~Shape"); }
  int id() const { return 1; }
};
struct Circle : Shape {
  int r;
  explicit Circle(int v) : r(v) {}
};
int use(int n) {
  Circle c(n);
  return c.id() + c.r;
}
