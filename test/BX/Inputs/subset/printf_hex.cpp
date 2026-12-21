// trap: printf -- `%x` (hex) is not in the subset: a located refusal.
#include <cstdio>

int main() {
    unsigned a = 3000000000u;
    std::printf("%d %u %x\n", a, a, a);
    return 0;
}
