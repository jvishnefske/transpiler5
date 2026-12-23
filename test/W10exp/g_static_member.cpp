struct H {
  static int g;
};
int H::g = 7;
int read2() { return H::g; }
