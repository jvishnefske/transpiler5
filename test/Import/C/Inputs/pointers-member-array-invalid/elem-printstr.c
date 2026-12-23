// A `const char *` slot run is not a string region either.
int puts(const char *);
struct H { const char *n[2]; };
struct H g;
int main(void) { puts(g.n[0]); return 0; }
