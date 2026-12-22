// trap: library -- std::vector<bool> is a bit-packed proxy container.
#include <vector>
#include <print>

int main() {
    std::vector<bool> v = {true, false};
    std::println("{}", static_cast<int>(v[0]));
    return 0;
}
