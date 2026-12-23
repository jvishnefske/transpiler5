#include <print>
template <typename T>
struct Box {
  T v;
  explicit Box(T x) : v(x) {}
  int get() const { return (int)v; }
};

struct Box_i32 {
  int v;
  int get() const { return v + 100; }
};

int main(int argc, char **) {
  Box b(argc);
  Box_i32 h;
  h.v = argc;
  std::println("{} {}", b.get(), h.get());
  return 0;
}
