enum class A : int { One = 1 };
int operator<<(A a, int b) { return a == A::One ? b * 2 : b; }
