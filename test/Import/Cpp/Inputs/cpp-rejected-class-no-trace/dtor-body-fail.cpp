// The surviving class-level BODY failure: a destructor is invoked
// implicitly, so its failing body cannot be contained and the FR-118 undo
// must still leave no trace.
#include <print>

struct C {
  int v = 1;
  C() = default;
  C(const C &) = delete;
  C &operator=(const C &) = delete;
  ~C() { trace_drop_C(*(int *)(long)v); }
  static void trace_drop_C(int seen) noexcept { std::println("dtor {}", seen); }
};

int uses(int n) {
  C c;
  c.v = n;
  return c.v;
}

int survivor(int n) { return n + 4; }
