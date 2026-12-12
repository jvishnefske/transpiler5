// trap: dangling -- an element reference and its vector (grown by the callee) in one call.
#include <cstdio>
#include <vector>

void grow_and_set(std::vector<int>& v, int& e) {
    v.push_back(1);
    e = 5;
}

int main() {
    std::vector<int> v = {1, 2, 3};
    grow_and_set(v, v[0]);
    std::printf("%d\n", v[0]);
    return 0;
}
