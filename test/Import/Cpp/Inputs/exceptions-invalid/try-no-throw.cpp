// The INACTIVE-plan control for try: a TU with no throw at all never
// activates the plan, and a try keeps the historical generic statement
// fallback — pinned so the plan gate can never widen silently.
int main() {
  int x = 0;
  try {
    x = 1;
  } catch (int e) {
    x = e;
  }
  return x;
}
