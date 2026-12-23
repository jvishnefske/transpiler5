struct Dim {
  int w;
  int h;
};
int use(void) {
  Dim d;
  d.w = 1;
  d.h = 2;
  auto &[w, h] = d;
  w = 9;
  return d.w;
}
