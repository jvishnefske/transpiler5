template <typename T>
struct Box {
  T v;
  explicit Box(T x) : v(x) {}
  template <typename U>
  U as() const { return (U)v; }
};

int use(int n) {
  Box b(n);
  return (int)b.as<double>();
}
