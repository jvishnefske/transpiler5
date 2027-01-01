int a[2];
int b[2];
int *g = a;

void f(void) { g = b; }
int rd(void) { return *g; }
int main(void) { return 0; }
