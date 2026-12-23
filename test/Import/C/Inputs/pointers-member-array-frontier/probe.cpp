// Sonar-clean twin (cpp:S5945 reports a C array in every C++ spelling): the
// array member this input pins is declared as one element annotated with its
// count, and emitrust-ast-probe's `local-arrays` case gives it the array type
// back (and its initializations) before the importer runs
// (tools/emitrust-ast-probe/DeclarationCases.cpp).
struct T { int tag; };
struct H {
  int n;
  [[clang::annotate("emitrust-probe array 4")]] T *m;
};
const H g = {};
int main() { return g.n; }
