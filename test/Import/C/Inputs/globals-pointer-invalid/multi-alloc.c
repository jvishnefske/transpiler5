#include <stdlib.h>
int *g;

void f1(void) { g = (int *)malloc(8); }
void f2(void) { g = (int *)malloc(12); }
int rd(void) { return *g; }
int main(void) { return 0; }
