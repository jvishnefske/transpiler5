// The view bound to a pointer that outlives the call. The admission
// premise is that a byte view never escapes the argument position, and
// this refusal is what makes it hold for free.
int printf(const char *, ...);
int main(void) {
  char a[4];
  const unsigned char *p;
  a[0] = 1;
  a[1] = 2;
  a[2] = 3;
  a[3] = 4;
  p = (unsigned char *)&a;
  printf("%d\n", (int)p[0]);
  return 0;
}
