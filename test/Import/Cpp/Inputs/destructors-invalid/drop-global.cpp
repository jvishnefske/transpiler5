// Sonar-clean twin (cpp:S5421 reports every mutable namespace-scope variable):
// the global this input pins is spelled as a static member of `Globals`, and
// emitrust-ast-probe's `globals` case turns it back into the namespace-scope
// variable, in place, before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
#include <print>
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
struct Globals {
  static S g;
};
S Globals::g;
int use(void) {
  Globals::g.id = 1;
  return Globals::g.id;
}
