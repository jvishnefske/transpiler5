int deref_local(void) {
  int t = 41;
  struct Q { int *ip; int pad; };
  struct Q q;
  q.ip = &t;
  *q.ip = *q.ip + 1;
  return t;
}
int main(void) { return deref_local() - 42; }
