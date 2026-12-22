// trap: printf -- `%u` of a negative int prints it as unsigned in C++ (4294967295); a Rust `{}` of an i32 prints -1.
#include <print>

int main() {
    int a = -1;
    std::println("{}", static_cast<unsigned>(a));
    return 0;
}
