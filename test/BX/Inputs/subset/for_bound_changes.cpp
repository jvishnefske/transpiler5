// trap: control flow -- a counting loop whose body changes the bound.
#include <print>

int main() {
    int n = 3;
    int s = 0;
    for (int i = 0; i < n; ++i) {
        if (i == 0) {
            n = 5;
        }
        s += i;
    }
    std::println("{}", s);
    return 0;
}
