typedef unsigned char u8;
typedef struct { u8 x[4]; u8 y[4]; } T;
static int f(T *t, const u8 *b) { t->x[0] = 1; return t->x[0] + b[0]; }
int run(T *t) { return f(t, t->y); }
