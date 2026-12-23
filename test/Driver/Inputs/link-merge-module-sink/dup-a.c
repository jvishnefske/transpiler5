struct P {
  int x;
  int y;
};
int consume(struct P p);
int consume(struct P p) { return p.x + p.y; }

