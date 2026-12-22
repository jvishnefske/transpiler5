// RealWorld C++ corpus (FR-46), project `shapes`: the dispatch loop.
// See report.hpp for why this lives in its own TU.

#include "report.hpp"
#include "shape.hpp"
#include <print>

int report(std::span<Shape *const> shapes) {
  int total = 0;
  for (const Shape *s : shapes) {
    int area = s->area_x100();
    std::println("{:<6} area={}.{:02} perim={}.{:02}", s->tag(), area / 100,
           area % 100, s->perimeter_x100() / 100, s->perimeter_x100() % 100);
    total = total + area;
  }
  return total;
}
