int hits;

int f(int a, ...) {
  return a;
}

int bump(void) {
  hits = hits + 1;
  return hits;
}

int main(void) {
  return f(1, bump());
}
