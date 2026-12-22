template <typename T>
struct Counted {
  static int count;
  T v;
  explicit Counted(T x) : v(x) {}
  int get() const { return v + count; }
};

template <typename T>
int Counted<T>::count = 0;

int use(int n) {
  Counted c(n);
  return c.get();
}
