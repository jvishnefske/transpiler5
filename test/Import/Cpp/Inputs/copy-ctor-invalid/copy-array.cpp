// Sonar-clean twin (cpp:S5945 reports a C array in every C++ spelling): the
// array local this input pins is declared as one element annotated with its
// count and reached as `&a` / `(&a)[0]`, and emitrust-ast-probe's
// `local-arrays` case gives it the array type back, in place, before the
// importer runs (tools/emitrust-ast-probe/DeclarationCases.cpp).
// Every copy bumps a generation count, so the copy constructor is a real
// user one, not the default spelled out.
struct A {
  int v = 0;
  A() = default;
  A(const A &o) : v(o.v + 1) {}
  A &operator=(const A &o) = default;
  ~A() = default;
};
int use() {
  [[clang::annotate("emitrust-probe array 2")]] A arr;
  return (&arr)[0].v;
}
