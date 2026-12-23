/* Sonar-clean twin: static analysis reports the cast below for dropping the
   parameter's const in every spelling. The parameter is a plain `struct B *`
   here; emitrust-ast-probe's `const-pointee` case gives it the original's
   `const struct B *` before the importer runs
   (tools/emitrust-ast-probe/DeclarationCases.cpp). */
typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };
static void bump(u8 *p) { p[0] = 1; }
void f(__attribute__((annotate("emitrust-probe const-pointee"))) struct B *c) {
  bump((void *)c->a);
}
