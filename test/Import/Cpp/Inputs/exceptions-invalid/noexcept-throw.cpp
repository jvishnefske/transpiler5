// Sonar-clean twin (cpp:S3743 reports a throw that reaches a noexcept
// function): `boom` is annotated instead of declared noexcept, and
// emitrust-ast-probe's `noexcept` case gives it the specifier (its type and
// every reference's) before the importer runs
// (tools/emitrust-ast-probe/DeclarationCases.cpp).
// noexcept is the closure boundary: a throw reaching one is
// std::terminate, and the terminate helper is wave-2.
[[clang::annotate("emitrust-probe noexcept")]] int boom(int x) {
  if (x == 0)
    throw 2;
  return x;
}
int main() { return boom(1); }
