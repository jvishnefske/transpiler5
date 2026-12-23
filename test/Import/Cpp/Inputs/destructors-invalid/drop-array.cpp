// Sonar-clean twin (cpp:S5945 reports a C array in every C++ spelling): the
// array local this input pins is declared as one element annotated with its
// count and reached as `&a` / `(&a)[0]`, and emitrust-ast-probe's
// `local-arrays` case gives it the array type back, in place, before the
// importer runs (tools/emitrust-ast-probe/DeclarationCases.cpp).
#include <print>
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(void) {
  [[clang::annotate("emitrust-probe array 3")]] S a;
  (&a)[0].id = 1;
  return (&a)[0].id;
}
