// trap: moved-from -- appending to a moved-from string.
#include <print>
#include <string>
#include <utility>

int main() {
    std::string s = "hello";
    std::string t = std::move(s);
    s += "x";
    std::println("{} {}", t.c_str(), s.c_str());
    return 0;
}
