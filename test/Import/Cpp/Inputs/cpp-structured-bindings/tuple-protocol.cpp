// A user type opting into the tuple-like protocol binds through get<i>
// calls, and the field-zip desugar would read the WRONG data (fields a/b
// vs get's b/a swap below) — emitDecompositionDecl carries a
// binding-is-the-zipped-field guard for exactly this. TODAY the guard is
// unreachable belt-and-braces: opting in requires a std::tuple_size
// specialization at file scope, and that template declaration already
// rejects as an unsupported top-level declaration (pinned here) before
// any binding imports. Authoring this file also flushed out TWO crashes
// on the way to that rejection: a class template partial specialization
// (IS-A RecordDecl) reaching importRecord/isByteRegionRecord as a
// DEPENDENT type used to blow the stack in clang's getTypeInfo instead
// of rejecting; both sites now guard on isDependentType().
#include <utility>
using std::size_t;
struct Swapped {
  int a;
  int b;
};
template <> struct std::tuple_size<Swapped> {
  static constexpr size_t value = 2;
};
template <size_t I> struct std::tuple_element<I, Swapped> {
  using type = int;
};
template <size_t I> int get(const Swapped &s) { return I == 0 ? s.b : s.a; }
int use(void) {
  Swapped s;
  s.a = 1;
  s.b = 2;
  auto [x, y] = s;
  return x;
}
