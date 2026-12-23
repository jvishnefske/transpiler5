// Sonar-clean twin (cpp:S5945 reports a C array in every C++ spelling): the
// array local this input pins is declared as one element annotated with its
// count and reached as `&a` / `(&a)[0]`, and emitrust-ast-probe's
// `local-arrays` case gives it the array type back, in place, before the
// importer runs (tools/emitrust-ast-probe/DeclarationCases.cpp).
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
int use(int n) {
  [[clang::annotate("emitrust-probe array 2")]] D a;
  (&a)[0].y = n;
  return (&a)[0].y;
}
