// trap: integer promotion -- `char + int` is an int (132); stored in a (signed) char it is -124.
#include <cstdio>

int main() {
    char c = 'z';
    char d = c + 10;
    int e = c + 10;
    std::printf("%d %d\n", static_cast<int>(d), e);
    return 0;
}
