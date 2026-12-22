#include <print>
namespace ns {
int from_a(int);
int from_b(int);
} // namespace ns
int main(int argc, char **) {
  std::println("{} {}", ns::from_a(argc), ns::from_b(argc));
  return 0;
}
