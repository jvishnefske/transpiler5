int a[2];
int *g = a;

int sum(const int *p) { return p[0]; }
int rd(void) { return sum(g); }
int main(void) { return 0; }
