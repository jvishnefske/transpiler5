// trap: evaluation order -- `i++ + i++` is unsequenced.
#include <cstdio>

int main() {
    int i = 1;
    const int a = i++ + i++;
    std::printf("%d %d\n", a, i);
    return 0;
}
