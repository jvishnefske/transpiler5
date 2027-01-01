enum class Huge : unsigned long long { V = 18446744073709551615ULL };
int use(Huge h) {
  return h == Huge::V ? 1 : 0;
}
