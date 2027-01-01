char c;
char *g = "hi";

void f(void) { g = &c; }
int rd(void) { return *g; }
int main(void) { return 0; }
