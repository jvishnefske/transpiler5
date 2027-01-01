#include <string>
void push_runtime(std::string &s, char c) {
  s += c;
  s.push_back(c);
}
void push_ascii_constant(std::string &s) {
  s += '!';
}
