// Sonar-clean twin (cpp:S1238 asks for the map to be taken by reference to
// const): the parameter is spelled `const std::map<int, int> &` and annotated,
// and emitrust-ast-probe's `by-value` case makes it the original's by-value
// parameter before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
#include <map>
int take([[clang::annotate("emitrust-probe by-value")]] const std::map<int, int> &m) {
  return (int)m.size();
}
