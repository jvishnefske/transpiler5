struct T { int tag; };
struct H { int n; T *m[4]; };
H g;
int main() { return g.n; }
