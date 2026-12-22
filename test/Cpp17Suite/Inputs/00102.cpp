// Cpp17Suite 00102: day-one PASS -- std::string usage inside the W2.3
// subset (literal ctor, += char, += literal, length/size, empty, c_str fed
// straight to std::println's {}, the twin of printf's %s).

#include <string>
#include <print>

int main() {
  std::string s = "cpp17";
  s += ':';
  s += "suite";
  int len = s.length();
  int sz = s.size();
  int em = s.empty();
  std::println("{} len={} size={} empty={}", s.c_str(), len, sz, em);
  return 0;
}
