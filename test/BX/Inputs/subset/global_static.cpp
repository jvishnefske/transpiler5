// trap: state -- a written `static` global.
#include <print>

static int hits = 0;

int main() {
    hits = hits + 1;
    std::println("{}", hits);
    return 0;
}
