#include <print>
struct box_i32 {
  int v;
  int w;
  int get() const { return v + 100; }
};

struct BoxI32 {
  int v;
  int get() const { return v + 7; }
};

int main(int argc, char **argv) {
  box_i32 a;
  a.v = argc;
  a.w = 0;
  BoxI32 b;
  b.v = argc;
  std::println("{} {}", a.get(), b.get());
  return 0;
}
