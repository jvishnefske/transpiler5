// trap: strings -- `<` and `==` compare bytes on both sides.
#include <cstdio>
#include <string>

int main() {
    std::string a = "abc";
    std::string b = "abd";
    std::printf("%d %d\n", static_cast<int>(a < b), static_cast<int>(a == b));
    return 0;
}
