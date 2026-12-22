// An address-taken closure member is THE unresolvable-edge shape: a call
// through the pointer would bypass the signature rewrite entirely.
int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
int main() {
  int (*fp)(int) = thrower;
  int ok = 0;
  try {
    ok = thrower(1);
  } catch (int e) {
    ok = e;
  }
  return fp(1) + ok;
}
