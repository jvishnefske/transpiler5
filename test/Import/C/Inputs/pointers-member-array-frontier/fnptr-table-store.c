struct T { int (*tab[3])(int); };
struct T g;
static int one(int v) { return v + 1; }
int main(void) { g.tab[0] = one; return 0; }
