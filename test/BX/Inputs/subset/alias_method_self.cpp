// trap: aliasing -- a member passed by reference to a non-const member function of its own object.
#include <cstdio>
#include <vector>

struct Bag {
    std::vector<int> items;
    void add_from(const std::vector<int>& other) {
        for (const int& x : other) {
            items.push_back(x);
        }
    }
};

int main() {
    Bag b = {{1, 2}};
    b.add_from(b.items);
    std::printf("%zu\n", b.items.size());
    return 0;
}
