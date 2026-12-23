#include <print>
struct ns_ns_box {
  int v;
  int get() const { return v; }
};

namespace ns {
struct box {
  int v;
  int get() const { return v + 100; }
};
} // namespace ns

int main(int argc, char **argv) {
  ns_ns_box a;
  a.v = argc;
  ns::box b;
  b.v = argc;
  std::println("{} {}", a.get(), b.get());
  return 0;
}
