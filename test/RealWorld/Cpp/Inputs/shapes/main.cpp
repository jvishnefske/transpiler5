// RealWorld C++ corpus (FR-46), project `shapes`: driver TU.
//
// Exercises: three derived classes constructed as locals, an array of
// base-class pointers holding them (no heap -- the objects outlive the array
// on the stack), and a cross-TU dispatch loop that calls three pure virtual
// methods through that base pointer. No dynamic allocation, so the only
// thing standing between this program and the transpiler is the inheritance
// and virtual-dispatch design itself.

#include "report.hpp"
#include "shape.hpp"
#include <array>
#include <print>

int main(void) {
  Rect r(6, 4);
  Circle c(3);
  RightTriangle t(3, 4);

  std::array<Shape *, 3> items = {&r, &c, &t};

  int total = report(items);
  std::println("total={}.{:02}", total / 100, total % 100);
  return 0;
}
