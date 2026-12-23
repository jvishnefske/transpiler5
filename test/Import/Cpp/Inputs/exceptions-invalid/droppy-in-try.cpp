// W2.17 divergence gate: C++ destroys a try-block local at try exit
// (BEFORE the handler runs); the image's places are function-scoped after
// structurization, so an observable destructor would fire at function
// exit instead. Rejected rather than allowed to diverge.
#include <print>
int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
class D {
public:
  int tag;
  explicit D(int t) : tag(t) {}
  ~D() { trace_drop_D(); }
  D(const D &) = delete;
  D &operator=(const D &) = delete;
  void trace_drop_D() const noexcept { std::println("dtor {}", tag); }
};
int main() {
  int ok = 0;
  try {
    D d(1);
    ok = thrower(0);
  } catch (int e) {
    ok = e;
  }
  return ok;
}
