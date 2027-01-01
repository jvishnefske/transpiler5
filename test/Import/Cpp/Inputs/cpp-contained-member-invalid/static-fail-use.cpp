struct Calc {
  static int helper(int n) { return *(int *)(long)n; }
  int v;
};
int use(int n) { return Calc::helper(n); }
