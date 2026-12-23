#include <print>
struct L {
  int id;
  explicit L(int i) : id(i) {}
  L(const L &o) : id(o.id) { std::println("copy"); }
  L &operator=(const L &o) {
    id = o.id + 1;
    return *this;
  }
  ~L() { trace_drop_L(); }
  void trace_drop_L() const noexcept { std::println("dtor {}", id); }
};
int take(L x) { return x.id; }
int use(int n) {
  L a(n);
  return take(a);
}
