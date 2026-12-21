int a[2];
int *g = a;

int rd(void) {
  int *p;
  p = g;
  return *p;
}

int main(void) { return 0; }
