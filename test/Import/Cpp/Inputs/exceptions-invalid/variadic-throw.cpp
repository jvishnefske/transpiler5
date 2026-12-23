// Sonar-clean twin (cpp:S923 reports every variadic definition, not a
// prototype): `vthrow` is spelled as its variadic prototype and
// `va_def_vthrow`, and emitrust-ast-probe's `variadic` case turns them back
// into the variadic definition before the importer runs
// (tools/emitrust-ast-probe/DeclarationCases.cpp).
int vthrow(int x, ...);
int va_def_vthrow(int x) {
  if (x == 0)
    throw 1;
  return x;
}
int main() {
  int ok = 0;
  try {
    ok = vthrow(1);
  } catch (int e) {
    ok = e;
  }
  return ok;
}
