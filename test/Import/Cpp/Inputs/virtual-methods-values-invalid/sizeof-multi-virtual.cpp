struct V {
  int id;
  virtual int f() { return id; }
  virtual int g() { return id + 1; }
};
int use(int n) {
  V v;
  v.id = n;
  return (int)sizeof(V) + v.id;
}
