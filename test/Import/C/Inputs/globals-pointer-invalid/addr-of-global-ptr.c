int a[2];
int *g = a;

int rd(void) { return *g; }

void esc(void) {
  int **pp = &g;
  *pp = 0;
}

int main(void) { return 0; }
