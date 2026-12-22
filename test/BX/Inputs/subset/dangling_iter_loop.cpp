// trap: dangling -- push_back inside a range-for over the same vector.
#include <vector>
#include <print>

int main() {
    std::vector v = {1, 2, 3};
    for (const int& x : v) {
        if (x == 1) {
            v.push_back(4);
        }
    }
    std::println("{}", v.size());
    return 0;
}
