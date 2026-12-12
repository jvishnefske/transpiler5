// trap: bounds -- s[s.size()] is DEFINED in C++ (the terminating '\0'); the Rust must agree, not panic.
#include <cstdio>
#include <string>

int main() {
    std::string s = "ab";
    std::printf("%d\n", static_cast<int>(s[s.size()]));
    return 0;
}
