#include "limits_local.h"

int scaled(int x);
int offset(int x);

int main(void) { return scaled(2) + offset(3); }

int scaled(int x) { return x * SCALE + BUMP; }

