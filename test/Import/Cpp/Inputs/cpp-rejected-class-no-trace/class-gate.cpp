#include <print>

// Rejected at the class level (the MOVE constructor -- the copy ctor
// specimen this section used before W2.23 is admitted now, and a move
// ctor is the same in-`importCXXMethods`, after-the-struct_def gate),
// i.e. from inside `importCXXMethods`, AFTER the struct_def already
// exists.
struct C {
  int v = 1;
  C() = default;
  C(C &&o) noexcept : v(o.v + 1) {}
  int get() const;
  ~C();
  C(const C &) = delete;
  C &operator=(const C &) = delete;
  void trace_drop_C() const noexcept { std::println("dtor {}", v); }
};

// Both out-of-line definitions are TOP-LEVEL items: they reach
// `importFunction` on their own and were the third leg of the half-import.
// With the class's name registration undone they take the located
// `method of an unimported class` cascade instead.
int C::get() const { return v; }
C::~C() { trace_drop_C(); }

int uses(int n) {
  C c;
  c.v = n;
  return c.get();
}

int survivor(int n) { return n + 1; }
