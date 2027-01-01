// trap: bounds -- pop_back on an empty vector is undefined in C++.
#include <print>
#include <vector>

int main() {
    std::vector<int> v;
    v.pop_back();
    std::println("{}", v.size());
    return 0;
}
