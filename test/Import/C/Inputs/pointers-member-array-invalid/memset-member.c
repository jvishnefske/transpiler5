// A whole-member byte splat over the slot run — lwIP's
// `memset(netif->client_data, 0, sizeof(netif->client_data))` shape. The
// FR-97 typed-splat image must not claim a run of cursor slots.
#include <string.h>
struct H { int *m[4]; int n; };
struct H g;
int main(void) { memset(g.m, 0, sizeof(g.m)); return g.n; }
