// trap: bounds -- s[s.size()] is DEFINED in C++ (the terminating '\0'); the Rust must agree, not panic.
#include <print>
#include <string>

int main() {
    std::string s = "ab";
    std::println("{}", static_cast<int>(s[s.size()]));
    return 0;
}
