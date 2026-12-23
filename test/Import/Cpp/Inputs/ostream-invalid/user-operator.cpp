#include <iostream>
struct T {
  int v;
  friend std::ostream &operator<<(std::ostream &o, const T &t) { return o << t.v; }
};
