struct Pure {
  int x;
  virtual int f() = 0;
};
int use() {
  Pure p;
  return 0;
}
