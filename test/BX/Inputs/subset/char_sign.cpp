// trap: conversions -- plain char is signed on this platform: (char)200 is -56.
#include <print>

int main() {
    auto c = static_cast<char>(200);
    unsigned char u = 200;
    int ci = c;
    int ui = u;
    bool lt = c < 0;
    std::println("{} {} {}", ci, ui, static_cast<int>(lt));
    return 0;
}
