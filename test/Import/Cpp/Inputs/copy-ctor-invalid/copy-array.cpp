// Every copy bumps a generation count, so the copy constructor is a real
// user one, not the default spelled out.
struct A {
  int v = 0;
  A() = default;
  A(const A &o) : v(o.v + 1) {}
  A &operator=(const A &o) = default;
  ~A() = default;
};
int use() {
  A arr[2];
  return arr[0].v;
}
