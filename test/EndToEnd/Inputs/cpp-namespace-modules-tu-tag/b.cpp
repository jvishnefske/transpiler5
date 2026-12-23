namespace ns {
static int helper(int v) { return v * 7; }
static const int bias = 9;
int from_b(int v) { return helper(v) * 100 + bias; }
} // namespace ns
