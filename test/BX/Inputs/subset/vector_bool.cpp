// trap: library -- std::vector<bool> is a bit-packed proxy container.
#include <cstdio>
#include <vector>

int main() {
    std::vector<bool> v = {true, false};
    std::printf("%d\n", static_cast<int>(v[0]));
    return 0;
}
