struct V {
  int x;
  friend V operator+(const V &a, const V &b) { V r; r.x = a.x + b.x; return r; }
};
