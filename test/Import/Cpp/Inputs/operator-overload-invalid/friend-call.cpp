struct B {
  int v;
  friend int operator+(B a, int b) { return a.v + b; }
};
int use(int n) {
  B b;
  b.v = n;
  return b + 5;
}
