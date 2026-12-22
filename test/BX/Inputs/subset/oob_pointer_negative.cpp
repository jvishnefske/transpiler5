// trap: bounds -- a negative pointer index.
#include <cstdio>
#include <vector>

int at(const int* p, int i) {
    return p[i];
}

int main() {
    std::vector<int> v = {1, 2, 3};
    std::printf("%d\n", at(v.data() + 1, -1));
    return 0;
}
