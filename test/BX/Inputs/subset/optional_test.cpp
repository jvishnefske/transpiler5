// trap: null -- std::optional is the library's nullable; not in the subset.
#include <print>
#include <optional>

int get(std::optional<int> o) {
    if (o) {
        return *o;
    }
    return -1;
}

int main() {
    std::println("{} {}", get(5), get(std::nullopt));
    return 0;
}
