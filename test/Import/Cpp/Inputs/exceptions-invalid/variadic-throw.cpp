int vthrow(int x, ...) {
  if (x == 0)
    throw 1;
  return x;
}
int main() {
  int ok = 0;
  try {
    ok = vthrow(1);
  } catch (int e) {
    ok = e;
  }
  return ok;
}
