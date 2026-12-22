template <typename... Ts>
struct Tup {
  int n = static_cast<int>(sizeof...(Ts));
  explicit Tup(Ts...) {}
  int get() const { return n; }
};

int use(void) {
  Tup a(1, 2.5);
  return a.get();
}
