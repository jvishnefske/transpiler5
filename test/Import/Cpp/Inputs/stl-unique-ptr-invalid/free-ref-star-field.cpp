#include <memory>
struct Node { int id; int tag; };
static void hi(int &x) { x += 1; }
void use(int a) { auto p = std::make_unique<Node>(); p->id = a; hi((*p).id); }
