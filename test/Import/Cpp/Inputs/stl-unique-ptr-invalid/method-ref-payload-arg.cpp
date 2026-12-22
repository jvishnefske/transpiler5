#include <memory>
struct Node { int id; int tag; };
struct Sink { int seen; void take(Node &n) {
    seen = n.id;
    n.tag = seen;
  } };
void use(int a) {
  auto p = std::make_unique<Node>();
  p->id = a;
  Sink s;
  s.take(*p);
}
