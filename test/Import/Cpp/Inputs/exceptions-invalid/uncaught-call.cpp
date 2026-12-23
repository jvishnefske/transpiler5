int thrower(int x) {
  if (x == 0)
    throw 1;
  return x;
}
int main() { return thrower(0); }
