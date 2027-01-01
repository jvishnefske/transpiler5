// An UNCAUGHT throw stays rejected: main can never rewrite its signature,
// and the stdio models diverge (native printf to a pipe is fully buffered
// and abort() does not flush; Rust println! flushes on the newline).
int main() {
  throw 3;
}
