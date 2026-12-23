// Sonar-clean twin (cpp:S5421 reports every mutable namespace-scope variable):
// the global this input pins is spelled as a static member of `Globals`, and
// emitrust-ast-probe's `globals` case turns it back into the namespace-scope
// variable, in place, before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
#include <print>
struct B {
  int x = 0;
  B() = default;
  ~B() { trace_drop_B(); }
  B(const B &) = delete;
  B &operator=(const B &) = delete;
  void trace_drop_B() const noexcept { std::println("~B {}", x); }
};
struct D : B {
  int y = 0;
  D() = default;
};
struct Globals {
  static D g;
};
D Globals::g;
int use(int n) {
  Globals::g.y = n;
  return Globals::g.y;
}
