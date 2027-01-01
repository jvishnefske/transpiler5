// Sonar-clean twin (cpp:S5945 reports a C array in every C++ spelling): the
// array member this input pins is declared as one element annotated with its
// count, and emitrust-ast-probe's `local-arrays` case gives it the array type
// back (and its initializations) before the importer runs
// (tools/emitrust-ast-probe/DeclarationCases.cpp).
#include <print>
struct Inner {
  int id;
  ~Inner() { trace_drop_Inner(); }
  void trace_drop_Inner() const noexcept { std::println("dtor {}", id); }
  Inner() = default;
  Inner(const Inner &) = delete;
  Inner &operator=(const Inner &) = delete;
};
struct Outer {
  int n;
  [[clang::annotate("emitrust-probe array 2")]] Inner in;
};
int use(void) {
  Outer o;
  o.n = 1;
  return o.n;
}
