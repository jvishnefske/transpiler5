// Converting a slot to an integer would expose the cursor encoding.
struct H { int *m[4]; };
struct H g;
int main(void) { return (int)(long)g.m[0]; }
