// A byte splat over the WHOLE record, which spans the slot run.
#include <string.h>
struct H { int *m[4]; int n; };
struct H g;
int main(void) { memset(&g, 0, sizeof(g)); return g.n; }
