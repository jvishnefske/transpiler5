// trap: dangling -- an element reference and its vector (grown by the callee) in one call.
#include <vector>
#include <print>

void grow_and_set(std::vector<int>& v, int& e) {
    v.push_back(1);
    e = 5;
}

int main() {
    std::vector v = {1, 2, 3};
    grow_and_set(v, v[0]);
    std::println("{}", v[0]);
    return 0;
}
