// trap: dangling -- a function returning a pointer. The subset refuses every
// pointer return type, which is what keeps a returned address of a local out;
// this sample's pointer is to the caller's live object (defined) and pins
// that refusal.
#include <cstdio>

const int* first(const int* p) {
    return p;
}

int main() {
    int x = 5;
    std::printf("%d\n", *first(&x));
    return 0;
}
