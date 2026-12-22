// noexcept is the closure boundary: a throw reaching one is
// std::terminate, and the terminate helper is wave-2.
int boom(int x) noexcept {
  if (x == 0)
    throw 2;
  return x;
}
int main() { return boom(1); }
