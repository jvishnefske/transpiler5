// A WINDOW of the array, not the array. The copy-out has to store back
// exactly the bytes the view covered, and this wave only has the
// whole-array form.
int printf(const char *, ...);
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  char a[4];
  a[0] = 1;
  a[1] = 2;
  a[2] = 3;
  a[3] = 4;
  ph((unsigned char *)&a[1], 2);
  return 0;
}
