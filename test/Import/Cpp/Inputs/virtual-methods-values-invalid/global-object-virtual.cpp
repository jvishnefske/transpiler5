// Sonar-clean twin (cpp:S5421 reports every mutable namespace-scope variable):
// the global this input pins is spelled as a static member of `Globals`, and
// emitrust-ast-probe's `globals` case turns it back into the namespace-scope
// variable, in place, before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
// The GLOBAL-object channel is closed UPSTREAM of the fence: a
// polymorphic class has a non-trivial default constructor (the vptr),
// so no global of it imports at all -- the located rejection sits at
// the global's own declaration and a pointer-to-global virtual call is
// unreachable (the single-object devirt gate additionally requires a
// LOCAL base, so if globals of polymorphic classes ever admit, the
// fence below this pin takes over; the mutating sibling is GLOBALMUT
// and global POINTERS stay out at the globals planner, GLOBALINIT --
// both in struct-pointer-methods-invalid.cpp).
struct S {
  int k;
  virtual int f() const { return 1 + k; }
};
struct Globals {
  static S g;
};
S Globals::g;
int use(int n) {
  const S *p = &Globals::g;
  return p->f() + n;
}
