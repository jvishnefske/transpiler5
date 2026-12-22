// trap: bounds -- back() / front() on a non-empty vector.
#include <vector>
#include <print>

int main() {
    std::vector v = {1};
    std::println("{} {}", v.back(), v.front());
    return 0;
}
