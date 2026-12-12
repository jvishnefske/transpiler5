// trap: dangling -- a pointer into a vector that is then grown.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v = {1, 2, 3};
    const int* p = v.data();
    v.push_back(4);
    std::printf("%d\n", p[0]);
    return 0;
}
