// Cpp17Suite 00901: frontier marker (corpus-only, no task) -- virtual
// dispatch through a base pointer. Deterministic output so the day this
// transpiles it classifies PASS, not MISCOMPILE; until then W2.0's
// base-class rejection keeps it UNSUPPORTED.
#include <print>

struct Shape {
  virtual int sides() const { return 0; }
  virtual ~Shape() = default;
  Shape() = default;
  Shape(const Shape &) = delete;
  Shape &operator=(const Shape &) = delete;
};

struct Tri : Shape {
  int sides() const override { return 3; }
};

int main() {
  Tri t;
  const Shape *s = &t;
  std::println("{} {}", s->sides(), t.sides());
  return 0;
}
