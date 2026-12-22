// scratch probe (scan branch only): which destructor spellings Sonar flags
#include <print>

void trace_nx(int id) noexcept { std::println("dtor {}", id); }
void trace_plain(int id) { std::println("dtor {}", id); }

struct A {
  int id;
  explicit A(int i) : id(i) {}
  ~A() { trace_nx(id); }
};

struct B {
  int id;
  explicit B(int i) : id(i) {}
  ~B() { trace_plain(id); }
};

struct C {
  int id;
  explicit C(int i) : id(i) {}
  static void say(int v) noexcept { std::println("dtor {}", v); }
  ~C() { say(id); }
};

int main() {
  A a(1);
  B b(2);
  C c(3);
  std::println("{} {} {}", a.id, b.id, c.id);
  return 0;
}
