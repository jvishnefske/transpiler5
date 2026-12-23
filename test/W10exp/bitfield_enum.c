enum Code { A, B };
struct P {
  unsigned code : 8;
  unsigned hot : 1;
};
int getc_(const struct P *p) { return (enum Code)p->code == B; }
