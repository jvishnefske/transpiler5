// trap: bounds -- pop_back on an empty vector is undefined in C++.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v;
    v.pop_back();
    std::printf("%zu\n", v.size());
    return 0;
}
