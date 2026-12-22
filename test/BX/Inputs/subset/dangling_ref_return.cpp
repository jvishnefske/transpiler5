// trap: dangling -- a function returning a reference to its parameter. The
// subset refuses reference returns, which is what keeps one bound to a
// temporary out; here it is bound to a named local that outlives the read
// (defined) and the refusal is the same.
#include <cstdio>

const int& pick(const int& a) {
    return a;
}

int main() {
    const int five = 5;
    const int& r = pick(five);
    std::printf("%d\n", r);
    return 0;
}
