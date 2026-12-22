#pragma once
namespace ns {
struct Box {
  int v;
  int get() const { return v + 100; }
};
} // namespace ns
