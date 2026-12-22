// A NON-CONSTANT index selects a target SET, not a target: exactly the
// shape lwIP's `lwip_stats.memp[i]` writes, and it must stay loud.
struct H { int *m[4]; };
struct H g;
int main(int argc, char **argv) { return *g.m[argc]; }
