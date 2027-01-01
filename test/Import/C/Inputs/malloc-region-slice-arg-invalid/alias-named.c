static int g(const int *a, const int *b) { return a[0] + b[1]; }
int f(void) {
  int arr[64];
  arr[0] = 1;
  arr[1] = 2;
  return g(arr, arr);
}
