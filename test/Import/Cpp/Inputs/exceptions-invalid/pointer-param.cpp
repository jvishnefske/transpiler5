// Wave-1 gate: arithmetic parameters only, so a closure member can never
// meet the pointer-decomposition planners (cursor/owner/cell machinery)
// whose call paths would bypass the carrier unwrap.
int pthrow(const int *p) {
  if (*p == 0)
    throw 1;
  return *p;
}
int main() {
  int v = 1;
  int ok = 0;
  try {
    ok = pthrow(&v);
  } catch (int e) {
    ok = e;
  }
  return ok;
}
