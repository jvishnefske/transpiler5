// trap: printf -- `%x` (hex) is not in the subset: a located refusal.
#include <print>

int main() {
    unsigned a = 3000000000u;
    std::println("{} {} {:x}", static_cast<int>(a), a, a);
    return 0;
}
