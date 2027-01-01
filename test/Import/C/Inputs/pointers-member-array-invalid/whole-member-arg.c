// Passing the WHOLE slot run as an `int **`: the decay hands out the
// address of a run of inert i64s.
struct H { int *m[4]; };
struct H g;
int use(int **p) { return **p; }
int main(void) { return use(g.m); }
