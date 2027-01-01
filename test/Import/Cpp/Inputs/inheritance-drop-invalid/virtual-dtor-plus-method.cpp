// W2.19a admits this class as a value and W2.19b admits the local
// single-object pointer call (it devirtualizes); the pin moved FORWARD
// again, to the pointer PARAMETER -- the caller set is open, so the
// pointee's dynamic type is genuinely unknown and the call stays a
// located rejection.
#include <print>
struct S {
  int id;
  virtual ~S() { trace_drop_S(); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
  void trace_drop_S() const noexcept { std::println("~S {}", id); }
  virtual int get() const { return id; }
};
int use(const S *p) {
  return p->get();
}
