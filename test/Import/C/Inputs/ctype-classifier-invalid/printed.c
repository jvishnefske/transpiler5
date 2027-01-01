#include <ctype.h>
int printf(const char *, ...);
void printed_use(int c) { printf("%d\n", isdigit(c)); }
