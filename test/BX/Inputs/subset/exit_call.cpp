// trap: control flow -- std::exit. Scylla turned exit into a panic (R-EXTERN-FN).
#include <cstdio>
#include <cstdlib>

int main() {
    std::printf("a\n");
    std::exit(3);
    return 0;
}
