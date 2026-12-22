struct Twin {
  int a;
  int b;
};
int use_p1(int);
int main(int argc, char **argv) {
  Twin t;
  t.a = argc + 2;
  t.b = argc + 3;
  return t.a + t.b + use_p1(argc);
}
