#include <print>
union U {
  int i;
  ~U() { trace_drop_U(); }
  void trace_drop_U() const noexcept { std::println("dtor"); }
  U() = default;
  U(const U &) = delete;
  U &operator=(const U &) = delete;
};
int use(void) {
  U u;
  u.i = 1;
  return u.i;
}
