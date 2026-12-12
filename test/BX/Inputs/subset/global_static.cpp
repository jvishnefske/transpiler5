// trap: state -- a written `static` global.
#include <cstdio>

static int hits = 0;

int main() {
    hits = hits + 1;
    std::printf("%d\n", hits);
    return 0;
}
