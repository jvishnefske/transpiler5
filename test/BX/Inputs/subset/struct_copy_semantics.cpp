// trap: value semantics -- copying a struct copies its vector member.
#include <vector>
#include <print>

struct Bag {
    std::vector<int> items;
    int tag;
};

int main() {
    Bag a = {{1, 2}, 7};
    Bag b = a;
    b.items.push_back(3);
    b.tag = 8;
    std::println("{} {} {} {}", a.items.size(), b.items.size(), a.tag, b.tag);
    return 0;
}
