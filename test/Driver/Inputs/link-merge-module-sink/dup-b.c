struct P {
  int x;
  int y;
};
int consume(struct P p);
int dup_b(int s) {
  struct P p;
  p.x = s;
  p.y = s + 1;
  return consume(p);
}

