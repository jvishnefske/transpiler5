typedef int vfn_t(int n, ...);
int callp(vfn_t *p) { return p(1, 2); }
