// `C` is rejected (move ctor -- the W2.23-admitted copy ctor no longer
// serves as the specimen); `struct c` idiomatically renames to the SAME
// emitted name. On HEAD the rejected class kept the claim and this
// importable POD was dropped as a name clash.
struct C {
  int v = 1;
  C() = default;
  C(C &&o) noexcept : v(o.v + 1) {}
  C(const C &) = delete;
  C &operator=(const C &) = delete;
  C &operator=(C &&) = delete;
  ~C() { v = 0; }
};

struct c {
  int w;
};

int good(int n) {
  struct c q;
  q.w = n;
  return q.w;
}
