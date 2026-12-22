#pragma once
template <typename T>
struct Box {
  T v;
  explicit Box(T x) : v(x) {}
  T get() const { return v; }
};
