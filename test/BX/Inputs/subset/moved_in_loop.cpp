// trap: moved-from -- std::move inside a loop of a variable declared outside it.
#include <print>
#include <utility>
#include <vector>

std::size_t eat(std::vector<int> v) {
    return v.size();
}

int main() {
    std::vector v = {1};
    std::size_t n = 0;
    for (int i = 0; i < 2; ++i) {
        n += eat(std::move(v));
    }
    std::println("{}", n);
    return 0;
}
