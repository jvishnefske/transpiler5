// trap: dangling -- a pointer declared null and bound later. The subset
// refuses the null pointer, which is what keeps a pointer that outlives its
// object's block out; here the object outlives the pointer's use (defined)
// and the refusal is the same.
#include <cstdio>

int main() {
    const int* p = nullptr;
    int x = 5;
    {
        p = &x;
    }
    std::printf("%d\n", *p);
    return 0;
}
