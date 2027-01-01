// The other symmetry axis: `char a[4]` IS admitted as a byte view, and the
// same code over `short a[4]` is the object representation of an ARRAY --
// a different piece of work, and it must keep its refusal.
int printf(const char *, ...);
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  static short a[4] = {1, 2, 3, 4};
  ph((unsigned char *)&a, sizeof(a));
  return 0;
}
