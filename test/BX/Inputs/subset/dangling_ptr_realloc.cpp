// trap: dangling -- a pointer into a vector that is then grown.
#include <vector>
#include <print>

int main() {
    std::vector v = {1, 2, 3};
    const int* p = v.data();
    v.push_back(4);
    std::println("{}", p[0]);
    return 0;
}
