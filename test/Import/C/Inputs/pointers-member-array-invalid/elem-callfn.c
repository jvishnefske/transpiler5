// Calling a `void *` slot through a function-pointer cast.
struct H { void *m[4]; };
struct H g;
int main(void) { ((void (*)(void))g.m[0])(); return 0; }
