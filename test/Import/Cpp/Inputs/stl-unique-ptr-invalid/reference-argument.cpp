#include <memory>
struct Cell {
  int v;
  explicit Cell(int x) : v(x) {}
  void into(int &out) const { out = v; }
};
void use(int a) {
  auto p = std::make_unique<Cell>(a);
  int z = 0;
  p->into(z);
}
