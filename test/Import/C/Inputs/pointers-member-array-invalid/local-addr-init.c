// A LOCAL brace initializer naming an address: FR-107 accepts only an
// all-null element list for the slot run (the `{0}` real declarations
// write), and an address element is a binding nothing records.
struct H { int *m[2]; int n; };
int main(void) { int a = 1; struct H l = { { &a }, 7 }; return l.n; }
