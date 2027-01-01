#include <string>
// The method spelling of the same store, rejected in the same words.
void pushback_high(std::string &s) { s.push_back('\x{ff}'); }
