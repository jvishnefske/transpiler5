#include <print>
int use_k1(int);
int use_k2(int);
int main(int argc, char **) {
  std::println("ks {} {}", use_k1(argc), use_k2(argc));
  return 0;
}
