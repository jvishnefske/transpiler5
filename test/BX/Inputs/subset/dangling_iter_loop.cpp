// trap: dangling -- push_back inside a range-for over the same vector.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v = {1, 2, 3};
    for (const int& x : v) {
        if (x == 1) {
            v.push_back(4);
        }
    }
    std::printf("%zu\n", v.size());
    return 0;
}
