int strcpy(char *, char *);
int main(void) {
  char a[8];
  char b[8];
  b[0] = 0;
  int r = strcpy(a, b);
  return r != 0;
}
