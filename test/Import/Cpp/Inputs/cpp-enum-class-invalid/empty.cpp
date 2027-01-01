enum class Empty {};
int use(Empty e) {
  return static_cast<int>(e == Empty{});
}
