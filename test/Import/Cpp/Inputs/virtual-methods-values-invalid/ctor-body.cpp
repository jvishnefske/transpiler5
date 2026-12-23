// Sonar-clean twin (cpp:S1699 reports an unqualified virtual call from a
// constructor): the call is spelled `B::f()`, and emitrust-ast-probe's
// `unqualified-ctor-calls` case drops the qualifier, giving the original's
// `f()`, before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
struct B {
  int r;
  virtual int f() { return 1; }
  B() { r = B::f(); }
};
int use() {
  B b;
  return b.r;
}
