double sin(double x) {
  return x + 1.0;
}

int main(void) {
  double y = sin(1.0);
  if (y > 0.0) {
    return 1;
  }
  return 0;
}
