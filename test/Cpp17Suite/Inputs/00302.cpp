// Cpp17Suite 00302: task-003 target -- string push_back(char) and clear(),
// the string-side siblings of the vector methods task-003 adds.

#include <string>
#include <print>

int main() {
  std::string s = "ab";
  s.push_back('c');
  s.push_back('!');
  int len_before = s.length();
  std::println("{} {}", s.c_str(), len_before);
  s.clear();
  int len_after = s.length();
  int em = s.empty();
  std::println("{} {}", len_after, em);
  return 0;
}
