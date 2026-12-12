// trap: control flow -- a loop bounded by v.size() whose body grows v.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v = {1, 2, 3};
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (v[i] == 1) {
            v.push_back(4);
        }
    }
    std::printf("%zu\n", v.size());
    return 0;
}
