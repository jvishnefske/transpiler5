struct S { int n; int *m[]; };
int f(const struct S *s) { return s->n; }
