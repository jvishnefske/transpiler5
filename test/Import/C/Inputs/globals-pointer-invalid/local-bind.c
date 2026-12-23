int *g;

void f(void) {
  static int x;
  g = &x;
}

int rd(void) { return *g; }
int main(void) { return 0; }
