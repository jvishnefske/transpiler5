struct S {
  int v;
};
extern int g1;
extern S g2;
int read1() { return g1 + g2.v; }
