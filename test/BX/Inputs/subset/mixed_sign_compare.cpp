// trap: mixed signedness -- `-1 < 1u` converts -1 to unsigned and is FALSE.
#include <cstdio>

int main() {
    int a = -1;
    unsigned b = 1;
    bool lt = a < b;
    std::printf("%d\n", static_cast<int>(lt));
    return 0;
}
