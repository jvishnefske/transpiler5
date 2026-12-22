enum class Big : unsigned int { V = 3000000000u };
int use(Big b) {
  return b == Big::V ? 1 : 0;
}
