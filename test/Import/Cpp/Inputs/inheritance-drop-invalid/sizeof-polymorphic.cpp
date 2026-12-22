#include <print>
struct V {
  int id;
  explicit V(int i) : id(i) {}
  virtual ~V() { trace_drop_V(); }
  V(const V &) = delete;
  V &operator=(const V &) = delete;
  void trace_drop_V() const noexcept { std::println("~V {}", id); }
};
int use(int n) {
  V v(n);
  return (int)sizeof(V) + v.id;
}
