// Comparing two slots would answer EQUAL for two different targets.
struct H { int *m[4]; };
struct H g;
int main(void) { return g.m[0] == g.m[1]; }
