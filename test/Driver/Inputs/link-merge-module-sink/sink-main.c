int printf(const char *, ...);
int f1(int);
int f2(int);
int main(int argc, char **argv) {
  printf("%d %d\n", f1(argc), f2(argc));
  return 0;
}

