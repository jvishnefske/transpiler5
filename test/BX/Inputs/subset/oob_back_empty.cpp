// trap: bounds -- back() / front() on a non-empty vector.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v = {1};
    std::printf("%d %d\n", v.back(), v.front());
    return 0;
}
