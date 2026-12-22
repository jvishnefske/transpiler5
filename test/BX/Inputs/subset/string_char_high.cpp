// trap: strings -- a byte above 0x7F pushed into a std::string (defined in C++; the subset's strings are ASCII).
#include <print>
#include <string>

int main() {
    std::string s = "a";
    s.push_back(static_cast<char>(200));
    std::println("{} {}", s.size(), static_cast<int>(s[1]));
    return 0;
}
