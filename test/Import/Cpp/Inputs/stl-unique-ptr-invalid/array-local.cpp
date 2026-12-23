// Sonar-clean twin (cpp:S5945 reports a C array in every C++ spelling): the
// array local this input pins is declared as one element annotated with its
// count and reached as `&a` / `(&a)[0]`, and emitrust-ast-probe's
// `local-arrays` case gives it the array type back, in place, before the
// importer runs (tools/emitrust-ast-probe/DeclarationCases.cpp).
#include <memory>
void use(void) { [[clang::annotate("emitrust-probe array 3")]] std::unique_ptr<int> a; }
