#include "mtufree.h"
int addc(int n) { W a; a.x = n; W b; b.x = n + 1; W c = plus_w(a, b); return c.x; }
