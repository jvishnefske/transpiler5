int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
int main() {
  int ok = 0;
  try {
    try {
      ok = thrower(0);
    } catch (int e) {
      ok = e;
    }
  } catch (int e) {
    ok = e + 1;
  }
  return ok;
}
