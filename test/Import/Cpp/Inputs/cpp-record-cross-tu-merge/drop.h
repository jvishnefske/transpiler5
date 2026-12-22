#pragma once
#include <print>
struct Keeper {
  int v;
  ~Keeper() { trace_drop_Keeper(); }
  void trace_drop_Keeper() const noexcept { std::println("keeper out {}", v); }
  Keeper() = default;
  Keeper(const Keeper &) = delete;
  Keeper &operator=(const Keeper &) = delete;
  int get() const { return v; }
};
