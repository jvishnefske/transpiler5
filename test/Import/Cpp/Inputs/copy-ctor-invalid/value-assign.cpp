// Sonar-clean twin (cpp:S1121 reports an assignment used as a value): the
// copy assignment is its own statement ahead of the return, and
// emitrust-ast-probe's `assignment-argument` case moves it into the call,
// giving the original's `take(b = a)`, before the importer runs
// (tools/emitrust-ast-probe/DeclarationCases.cpp).
// The memberwise lowering is statement-position ONLY: the operator's `T&`
// result has no representation, so a VALUE use keeps a located rejection --
// with the honest wording, not the pre-W2.23 "omitted from class" message.
struct T {
  int v;
};
int take(T x) { return x.v; }
int use(int n) {
  T a;
  T b;
  a.v = n;
  b = a;
  return take(b);
}
