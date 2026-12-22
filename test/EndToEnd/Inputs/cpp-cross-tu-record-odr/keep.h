#pragma once
#include <print>
struct Keeper {
  int v;
  ~Keeper() { std::println("keeper out {}", v); }
  int get() const { return v; }
};
