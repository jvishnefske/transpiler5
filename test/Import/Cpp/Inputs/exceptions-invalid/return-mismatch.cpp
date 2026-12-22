// Wave-1 gate: Ok0 and Err0 share ONE payload type, so a closure member
// must return the thrown payload type (a single payload match serves both
// the value and the propagation — the byte-diff-verified unwrap shape).
double dthrow(int x) {
  if (x == 0)
    throw 1;
  return 1.5;
}
int main() {
  int ok = 0;
  try {
    ok = (int)dthrow(1);
  } catch (int e) {
    ok = e;
  }
  return ok;
}
