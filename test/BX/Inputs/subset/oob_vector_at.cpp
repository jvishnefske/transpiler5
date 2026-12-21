// trap: bounds -- v.at(i) throws; the subset has operator[] only.
#include <cstdio>
#include <vector>

int main() {
    std::vector v = {1, 2, 3};
    std::printf("%d\n", v.at(1));
    return 0;
}
