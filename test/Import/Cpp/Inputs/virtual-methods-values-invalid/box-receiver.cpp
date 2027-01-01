// The Box-payload spelling of the fence, plus the upcast initializer
// that would break the same-T payload invariant rejecting on its own.
#include <memory>
struct B {
  int k;
  virtual int f() { return 1 + k; }
};
struct D : B {
  int f() override { return 3 + k; }
};
int use() {
  auto p = std::make_unique<B>();
  p->k = 2;
  return p->f();
}
