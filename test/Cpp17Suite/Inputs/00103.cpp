// Cpp17Suite 00103: day-one PASS -- W2.2 subset: non-virtual methods, a
// user constructor with a member-initializer list, and overload dispatch
// by both arity (one int vs two ints) and type (int vs bool). Every
// overload mutates the object, so a `const` on the bool one cannot turn the
// type dispatch into an ambiguity against the int one.
#include <print>

class Counter {
public:
  int total;
  int queries = 0;
  explicit Counter(int start) : total(start) {}
  int add(int x) {
    total += x;
    return total;
  }
  int add(int x, int y) {
    total += x + y;
    return total;
  }
  int add(bool flag) {
    queries += 1;
    return flag ? total : -total;
  }
};

int main() {
  Counter c(10);
  int r1 = c.add(5);
  int r2 = c.add(2, 3);
  int r3 = c.add(true);
  int r4 = c.add(false);
  std::println("{} {} {} {}", r1, r2, r3, r4);
  return 0;
}
