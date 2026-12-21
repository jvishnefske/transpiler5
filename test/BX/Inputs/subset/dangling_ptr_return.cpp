// trap: dangling -- a function returning a pointer. The subset refuses every
// pointer return type, which is what keeps a returned address of a local
// out; this sample returns the address of a namespace-scope constant, which
// outlives every caller (defined), and pins that same refusal.
#include <cstdio>

const int kFive = 5;

const int* local() {
    return &kFive;
}

int main() {
    std::printf("%d\n", *local());
    return 0;
}
