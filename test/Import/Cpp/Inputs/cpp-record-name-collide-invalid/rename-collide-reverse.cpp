#include <print>
struct BoxI32 {
  int v;
  int get() const { return v + 7; }
};

struct box_i32 {
  int v;
  int get() const { return v + 100; }
};

int main(int argc, char **argv) {
  BoxI32 b;
  b.v = argc;
  box_i32 a;
  a.v = argc;
  std::println("{} {}", a.get(), b.get());
  return 0;
}
