// trap: printf -- `%d` of an unsigned value prints it as signed in C++ (-1294967296); a Rust `{}` of a u32 prints 3000000000.
#include <print>

int main() {
    unsigned a = 3000000000u;
    std::println("{}", static_cast<int>(a));
    return 0;
}
