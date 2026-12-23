// Sonar-clean twin (c:S923 reports every variadic definition, not a
// prototype): `f` is spelled as its variadic prototype and `va_def_f`, and
// emitrust-ast-probe's `variadic` case turns them back into the variadic
// definition before the importer runs (tools/emitrust-ast-probe/
// DeclarationCases.cpp).
int hits;

int f(int a, ...);
int va_def_f(int a) {
  return a;
}

int bump(void) {
  hits = hits + 1;
  return hits;
}

int main(void) {
  return f(1, bump());
}
