typedef unsigned char u8;
typedef struct { u8 x[4]; u8 y[4]; } T;
static int f(const T *t, const u8 *b) { return t->x[0] + b[0]; }
int run(const T *t) { return f(t, t->y); }
