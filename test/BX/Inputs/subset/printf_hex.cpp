// trap: printf -- the hex presentation (`%x`, std::format's `{:x}`) is not in the subset: a located refusal.
#include <print>

int main() {
    unsigned a = 3000000000u;
    std::println("{} {:x}", a, a);
    return 0;
}
