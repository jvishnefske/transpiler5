struct W {
  int x;
};
inline W plus_w(const W &a, const W &b) { W r; r.x = a.x + b.x; return r; }
