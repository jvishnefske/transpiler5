const int g = 0;

template <const int *P>
struct R {
  int get() const { return *P; }
};

int use(void) {
  R<&g> r;
  return r.get();
}
