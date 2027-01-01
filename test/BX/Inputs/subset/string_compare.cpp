// trap: strings -- `<` and `==` compare bytes on both sides.
#include <print>
#include <string>

int main() {
    std::string a = "abc";
    std::string b = "abd";
    std::println("{} {}", static_cast<int>(a < b), static_cast<int>(a == b));
    return 0;
}
