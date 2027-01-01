// ONE thrown payload type per TU: one carrier enum threads every
// signature, so a second payload type has no representation.
int f(int x) {
  if (x == 0)
    throw 1;
  return x;
}
double g(double x) {
  if (x < 1.0)
    throw 2.5;
  return x;
}
int main() {
  int ok = 0;
  try {
    ok = f(1) + (int)g(2.0);
  } catch (int e) {
    ok = e;
  }
  return ok;
}
