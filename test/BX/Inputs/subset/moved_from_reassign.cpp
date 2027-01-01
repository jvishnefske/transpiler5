// trap: moved-from -- assigning a new value to a moved-from vector (legal in both languages).
#include <print>
#include <utility>
#include <vector>

int main() {
    std::vector v = {1, 2};
    std::vector<int> w = std::move(v);
    v = {9};
    std::println("{} {}", w.size(), v.size());
    return 0;
}
