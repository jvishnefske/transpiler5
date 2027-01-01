struct C {
  int v;
  int bad() const { return *(int *)(long)v; }
  int good() const { return v + 1; }
};
int use(int n) {
  C c;
  c.v = n;
  return c.bad() + c.good();
}
