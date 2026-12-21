int printf(const char *, ...);
char g[4] = {1, 2, 3, 4};
static void ph(unsigned char *p, int n) {
  int i;
  for (i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  ph((unsigned char *)g, sizeof(g));
  return 0;
}
