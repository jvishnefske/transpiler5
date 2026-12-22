struct S {
  int id;
  ~S();
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(void) {
  S s;
  s.id = 1;
  return s.id;
}
