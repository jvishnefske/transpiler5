#include <print>
namespace ns {
struct box {
  int v;
  int get() const { return v + 100; }
};
} // namespace ns

struct ns_ns_box {
  int v;
  int get() const { return v; }
};

int main(int argc, char **argv) {
  ns::box b;
  b.v = argc;
  ns_ns_box a;
  a.v = argc;
  std::println("{} {}", a.get(), b.get());
  return 0;
}
