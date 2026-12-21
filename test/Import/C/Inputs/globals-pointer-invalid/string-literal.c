char *g;

void f(void) { g = "hi"; }
int rd(void) { return *g; }
int main(void) { return 0; }
