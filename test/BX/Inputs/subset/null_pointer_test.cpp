// trap: null -- `p == nullptr`: the subset has no null pointer. Scylla erased the test (R-NULL).
#include <cstdio>

int get(const int* p) {
    if (p == nullptr) {
        return -1;
    }
    return *p;
}

int main() {
    int x = 5;
    std::printf("%d %d\n", get(&x), get(nullptr));
    return 0;
}
