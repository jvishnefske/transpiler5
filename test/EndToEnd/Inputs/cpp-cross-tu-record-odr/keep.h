#pragma once
#include <print>
// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void keeper_dtor_line(int a0) noexcept { std::println("keeper out {}", a0); }
struct Keeper {
  int v;
  Keeper() = default;
  Keeper(const Keeper &) = delete;
  Keeper &operator=(const Keeper &) = delete;
  ~Keeper() { keeper_dtor_line(v); }
  int get() const { return v; }
};
