struct S {
  int id;
};
int sub(int n) {
  S a;
  (&a)[0].id = n;
  return (&a)[0].id;
}
