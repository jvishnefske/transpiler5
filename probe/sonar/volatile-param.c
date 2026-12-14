/* Scratch probe: which spellings of a volatile parameter does SonarCloud report? Not for merge. */
int f1(volatile int v) { return v + 1; }
int f2(volatile int v) {
  v = v + 1;
  return v;
}
int f3(volatile int v) {
  int w = v;
  w += v;
  return w;
}
int f4(int *volatile p) { return *p; }
int f5(const volatile int v) { return v; }
int f6(int x[volatile 1]) { return x[0]; }
int main(void) {
  int a = 1;
  int b[1] = {2};
  return f1(a) + f2(a) + f3(a) + f4(&a) + f5(a) + f6(b);
}
