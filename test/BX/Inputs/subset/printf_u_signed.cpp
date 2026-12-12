// trap: printf -- `%u` of a negative int prints it as unsigned in C++ (4294967295); a Rust `{}` of an i32 prints -1.
#include <cstdio>

int main() {
    int a = -1;
    std::printf("%u\n", a);
    return 0;
}
