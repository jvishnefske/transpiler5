#include <memory>
struct R {
  int v;
  explicit R(int x) : v(x) {}
  explicit R(float x) : v(static_cast<int>(x)) {}
  ~R() = default;
  R(const R &) = delete;
  R &operator=(const R &) = delete;
};
void use(int a) { auto p = std::make_unique<R>(a); }
