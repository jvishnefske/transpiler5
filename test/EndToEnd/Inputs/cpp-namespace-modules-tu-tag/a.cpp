namespace ns {
static int helper(int v) { return v + 1; }
static const int bias = 5;
int from_a(int v) { return helper(v) * 100 + bias; }
} // namespace ns
