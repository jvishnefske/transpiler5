// trap: uninitialized -- a constructor that initializes a member in its body
// rather than its member-initializer list (left uninitialized until then);
// the subset refuses any such constructor.
#include <cstdio>

struct P {
    int x;
    int y;
    explicit P(int a) : x(a) { y = 0; }
};

int main() {
    P p(1);
    p.y = 2;
    std::printf("%d\n", p.x + p.y);
    return 0;
}
