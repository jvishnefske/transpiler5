// A class payload stays rejected: a struct RIDES the enum fine, but
// reading its field in a match arm has no op (emitrust.member needs an
// lvalue; a match arm binds an SSA value).
struct P {
  int a;
};
int f(int x) {
  if (x == 0)
    throw P();
  return x;
}
int main() { return f(1); }
