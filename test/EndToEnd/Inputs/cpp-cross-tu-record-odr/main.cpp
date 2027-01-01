#include <print>
int use_pod(int);
int use_droppy(int);
int main(int argc, char **) {
  int a = use_pod(argc);
  int b = use_droppy(argc);
  std::println("sums {} {}", a, b);
  return 0;
}
