// trap: dangling -- a pointer that outlives the block of the object it points to.
#include <cstdio>

int main() {
    const int* p = nullptr;
    {
        int x = 5;
        p = &x;
    }
    std::printf("%d\n", *p);
    return 0;
}
