// A never-reassigned fn-ptr to a NON-hosted external variadic cannot
// devirtualize (no printf routing exists for it) and falls back to the
// same variadic-fn-ptr rejection (existing wording, reused).
int external_log(const char *, ...);
int (*const logptr)(const char *, ...) = &external_log;
int main(void) {
  logptr("%d\n", 1);
  return 0;
}
