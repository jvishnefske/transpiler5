#include <print>
struct Box_i32 {
  int v;
  int get() const { return v + 100; }
};

template <typename T>
struct Box {
  T v;
  explicit Box(T x) : v(x) {}
  int get() const { return (int)v; }
};

int main(int argc, char **) {
  Box_i32 h;
  h.v = argc;
  Box b(argc);
  std::println("{} {}", h.get(), b.get());
  return 0;
}
