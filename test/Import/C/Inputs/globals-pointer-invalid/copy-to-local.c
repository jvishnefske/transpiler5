int a[2];
int *g = a;

int rd(void) {
  const int *p;
  p = g;
  return *p;
}

int main(void) { return 0; }
