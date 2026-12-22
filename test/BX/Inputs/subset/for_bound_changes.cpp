// trap: control flow -- a counting loop whose body changes the bound.
#include <cstdio>

int main() {
    int n = 3;
    int s = 0;
    for (int i = 0; i < n; ++i) {
        if (i == 0) {
            n = 5;
        }
        s += i;
    }
    std::printf("%d\n", s);
    return 0;
}
