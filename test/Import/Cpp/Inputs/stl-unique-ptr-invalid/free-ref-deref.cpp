#include <memory>
struct Node { int id; int tag; };
static void h(Node &n) { n.id += 1; }
void use(int a) { auto p = std::make_unique<Node>(); p->id = a; h(*p); }
