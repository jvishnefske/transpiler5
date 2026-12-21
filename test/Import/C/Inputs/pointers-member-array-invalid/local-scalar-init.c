// A non-list initializer for the slot run (here a compound literal) is
// outside the accepted all-null brace shape and names the position.
struct H { int *m[2]; int n; };
int a = 1;
int main(void) { struct H l = { (int *[2]){ &a, 0 }, 7 }; return l.n; }
