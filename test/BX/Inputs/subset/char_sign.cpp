// trap: conversions -- plain char is signed on this platform: (char)200 is -56.
#include <cstdio>

int main() {
    char c = static_cast<char>(200);
    unsigned char u = 200;
    int ci = c;
    int ui = u;
    bool lt = c < 0;
    std::printf("%d %d %d\n", ci, ui, static_cast<int>(lt));
    return 0;
}
