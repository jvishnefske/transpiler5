// The INACTIVE-plan control: when the only throw in the TU lives in a
// method body, the planner's walk (which skips method bodies by design)
// never activates, and the historical generic wording is preserved
// verbatim under the FR-112 omission.
class S {
public:
  int get(int k) const {
    if (k == 0)
      throw 3;
    return k;
  }
};
int main() {
  S s;
  return s.get(0);
}
