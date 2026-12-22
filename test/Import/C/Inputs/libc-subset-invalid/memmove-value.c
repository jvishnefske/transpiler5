int memmove(char *, char *, int);
int main(void) {
  char a[8];
  char b[8];
  b[0] = 0;
  int r = memmove(a, b, 1);
  return r != 0;
}
