// Cpp17Suite 01003: RAII -- user-declared destructors lowered to Rust's
// `impl Drop`. Deterministic stdout that makes DROP ORDER observable: a
// destructor prints, so reverse-declaration-order destruction of
// function-scope locals, per-iteration destruction of a loop-body local,
// destruction of an if-branch local, and destruction of a class-template
// instantiation's object at end of main are all visible in the diff
// against the committed clang++ -std=c++23 reference output.
#include <print>

struct Tracer {
  int id;
  explicit Tracer(int i) : id(i) { std::println("ctor {}", id); }
  Tracer(const Tracer &) = delete;
  Tracer &operator=(const Tracer &) = delete;
  Tracer(Tracer &&) = delete;
  Tracer &operator=(Tracer &&) = delete;
  void bump(int d) { id += d; std::println("bump {}", id); }
  ~Tracer() { trace_drop_Tracer(); }
  void trace_drop_Tracer() const noexcept { std::println("dtor {}", id); }
};

template <typename T>
struct Guard {
  T v;
  explicit Guard(T x) : v(x) { std::println("guard ctor {}", (int)v); }
  Guard(const Guard &) = delete;
  Guard &operator=(const Guard &) = delete;
  Guard(Guard &&) = delete;
  Guard &operator=(Guard &&) = delete;
  ~Guard() { trace_drop_Guard(); }
  void trace_drop_Guard() const noexcept { std::println("guard dtor {}", (int)v); }
};

static int scoped(int n) {
  Tracer a(n);
  a.bump(1);
  for (int i = 0; i < 2; i++) {
    Tracer c(100 + i);
    c.bump(i);
  }
  if (n > 1) {
    Tracer t(900);
    t.bump(9);
  }
  Tracer b(n + 10);
  b.bump(2);
  return a.id + b.id;
}

int main() {
  std::println("scoped={}", scoped(2));
  Guard g(7);
  std::println("done");
  return 0;
}
