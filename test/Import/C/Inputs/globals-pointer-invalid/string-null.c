char *g = "hi";

void f(void) { g = 0; }
int rd(void) { return *g; }
int main(void) { return 0; }
