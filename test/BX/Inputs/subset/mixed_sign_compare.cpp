// trap: mixed signedness -- `1 < 4000000000u` converts the int to unsigned
// and is TRUE, where a comparison done as signed (4000000000 wraps negative
// in int) would be false; the int is never negative, so the C++ answer is not
// the surprising one, but a lost conversion still changes it.
#include <cstdio>

int main() {
    int a = 1;
    unsigned b = 4000000000u;
    bool lt = a < b;
    std::printf("%d\n", static_cast<int>(lt));
    return 0;
}
