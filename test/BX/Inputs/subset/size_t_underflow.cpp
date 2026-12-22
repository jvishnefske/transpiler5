// trap: conversions -- size() - 1 on an empty vector wraps to a huge size_t; the signed difference is -1.
#include <cstddef>
#include <vector>
#include <print>

int main() {
    std::vector<int> v;
    std::size_t last = v.size() - 1;
    bool big = last > 100;
    long long d = static_cast<long long>(v.size()) - 1;
    std::println("{} {}", static_cast<int>(big), d);
    return 0;
}
