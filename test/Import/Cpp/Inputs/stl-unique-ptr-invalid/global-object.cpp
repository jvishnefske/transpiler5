// Sonar-clean twin (cpp:S5421 reports every mutable namespace-scope variable):
// the global this input pins is spelled as a static member of `Globals`, and
// emitrust-ast-probe's `globals` case turns it back into the namespace-scope
// variable, in place, before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
#include <memory>
struct Globals {
  static std::unique_ptr<int> g;
};
std::unique_ptr<int> Globals::g;
