struct Cfg {
  int a;
#ifdef WIDE
  int b;
#endif
};
int use_cfg(struct Cfg c);

